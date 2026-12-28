// The byte encoding values cross the native/managed boundary in (the twin of DotNetValues.cpp): one tag byte, then
// the value, little-endian. Managed values are null, bool, long, double, string, double[], string[], Entity, Entity[],
// Record and Record[]: the ScriptValue kinds.

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Numerics;
using System.Text;

namespace Meow2.Scripting.Hosting
{
    /// <summary>The tag before each encoded value; the same numbers as DotNetValues.h.</summary>
    internal enum Tag : byte
    {
        Nil = 0,
        Bool = 1,
        Int = 2,
        Number = 3,
        String = 4,
        Numbers = 5,
        Strings = 6,
        Entity = 7,
        Entities = 8,
        Record = 9,
        Records = 10,
    }

    /// <summary>Writes values into a growing buffer.</summary>
    internal sealed class ValueWriter
    {
        // Records in records: past any real use, and an end for one that holds itself (a stack overflow would end the
        // whole process).
        private const int c_deepest = 32;

        private byte[] m_buffer = new byte[256];

        /// <summary>The bytes written so far.</summary>
        public ReadOnlySpan<byte> Written => m_buffer.AsSpan(0, Length);

        /// <summary>How many bytes are written.</summary>
        public int Length { get; private set; }

        /// <summary>Starts again (keeps the buffer).</summary>
        public void Clear() => Length = 0;

        private Span<byte> Take(int count)
        {
            if (Length + count > m_buffer.Length)
            {
                Array.Resize(ref m_buffer, Math.Max(m_buffer.Length * 2, Length + count));
            }
            Span<byte> span = m_buffer.AsSpan(Length, count);
            Length += count;
            return span;
        }

        public void Byte(byte value) => Take(1)[0] = value;

        public void UInt32(uint value) => BinaryPrimitives.WriteUInt32LittleEndian(Take(4), value);

        public void Int64(long value) => BinaryPrimitives.WriteInt64LittleEndian(Take(8), value);

        public void Double(double value) => BinaryPrimitives.WriteDoubleLittleEndian(Take(8), value);

        public void String(string value)
        {
            int count = Encoding.UTF8.GetByteCount(value);
            UInt32((uint)count);
            Encoding.UTF8.GetBytes(value, Take(count));
        }

        private void Numbers(ReadOnlySpan<double> values)
        {
            Byte((byte)Tag.Numbers);
            UInt32((uint)values.Length);
            foreach (double value in values)
            {
                Double(value);
            }
        }

        /// <summary>
        /// Writes a value as the engine reads it. Besides the managed ScriptValue kinds it takes the other whole and
        /// floating-point types, arrays of them, System.Numerics vectors and lists; anything else is an error.
        /// </summary>
        /// <param name="value">The value.</param>
        /// <exception cref="ScriptException">For a value the engine can't take.</exception>
        public void Value(object? value) => Value(value, 0);

        private void Value(object? value, int depth)
        {
            if (depth > c_deepest)
            {
                throw new ScriptException($"records are more than {c_deepest} deep (does one hold itself?)");
            }
            switch (value)
            {
                case null:
                    Byte((byte)Tag.Nil);
                    break;
                case bool flag:
                    Byte((byte)Tag.Bool);
                    Byte(flag ? (byte)1 : (byte)0);
                    break;
                case long or int or short or sbyte or byte or ushort or uint:
                    Byte((byte)Tag.Int);
                    Int64(Convert.ToInt64(value));
                    break;
                case ulong big:
                    Byte((byte)Tag.Int);
                    Int64(unchecked((long)big));
                    break;
                case double or float or decimal:
                    Byte((byte)Tag.Number);
                    Double(Convert.ToDouble(value));
                    break;
                case string text:
                    Byte((byte)Tag.String);
                    String(text);
                    break;
                case double[] numbers:
                    Numbers(numbers);
                    break;
                case float[] floats:
                    Numbers(Array.ConvertAll(floats, f => (double)f));
                    break;
                case int[] ints:
                    Numbers(Array.ConvertAll(ints, i => (double)i));
                    break;
                case long[] longs:
                    Numbers(Array.ConvertAll(longs, l => (double)l));
                    break;
                case List<double> list:
                    Numbers(list.ToArray());
                    break;
                case Vector2 v:
                    Numbers(stackalloc double[] { v.X, v.Y });
                    break;
                case Vector3 v:
                    Numbers(stackalloc double[] { v.X, v.Y, v.Z });
                    break;
                case Vector4 v:
                    Numbers(stackalloc double[] { v.X, v.Y, v.Z, v.W });
                    break;
                case string[] texts:
                    Byte((byte)Tag.Strings);
                    UInt32((uint)texts.Length);
                    foreach (string text in texts)
                    {
                        String(text ?? "");
                    }
                    break;
                case Entity { IsNone: true }:
                    Byte((byte)Tag.Nil); // no entity is nil, as in Lua (SetParent(Entity.None) makes a root)
                    break;
                case Entity entity:
                    Byte((byte)Tag.Entity);
                    UInt32(entity.Handle);
                    break;
                case Entity[] entities:
                    Byte((byte)Tag.Entities);
                    UInt32((uint)entities.Length);
                    foreach (Entity entity in entities)
                    {
                        UInt32(entity.Handle);
                    }
                    break;
                case Record record:
                    Byte((byte)Tag.Record);
                    UInt32((uint)record.Names.Count);
                    foreach (string name in record.Names)
                    {
                        String(name);
                        Value(record[name], depth + 1);
                    }
                    break;
                case List<Record> list:
                    Value(list.ToArray(), depth);
                    break;
                case Record[] records:
                    Byte((byte)Tag.Records);
                    UInt32((uint)records.Length);
                    foreach (Record record in records)
                    {
                        Value(record ?? new Record(), depth + 1);
                    }
                    break;
                default:
                    throw new ScriptException($"a {value.GetType().Name} can't be passed to the engine");
            }
        }
    }

    /// <summary>Reads values the native side encoded.</summary>
    internal ref struct ValueReader
    {
        private readonly ReadOnlySpan<byte> m_data;
        private int m_at;

        public ValueReader(ReadOnlySpan<byte> data)
        {
            m_data = data;
            m_at = 0;
        }

        /// <summary>Whether everything was read.</summary>
        public readonly bool AtEnd => m_at >= m_data.Length;

        private ReadOnlySpan<byte> Take(int count)
        {
            if (count < 0 || m_at + count > m_data.Length)
            {
                throw new InvalidOperationException("truncated value from the engine");
            }
            ReadOnlySpan<byte> span = m_data.Slice(m_at, count);
            m_at += count;
            return span;
        }

        public byte Byte() => Take(1)[0];

        public uint UInt32() => BinaryPrimitives.ReadUInt32LittleEndian(Take(4));

        public long Int64() => BinaryPrimitives.ReadInt64LittleEndian(Take(8));

        public double Double() => BinaryPrimitives.ReadDoubleLittleEndian(Take(8));

        public string String() => Encoding.UTF8.GetString(Take((int)UInt32()));

        /// <summary>One value.</summary>
        /// <returns>null, bool, long, double, string, double[], string[], Entity, Entity[], Record or
        ///     Record[].</returns>
        public object? Value()
        {
            Tag tag = (Tag)Byte();
            switch (tag)
            {
                case Tag.Nil:
                    return null;
                case Tag.Bool:
                    return Byte() != 0;
                case Tag.Int:
                    return Int64();
                case Tag.Number:
                    return Double();
                case Tag.String:
                    return String();
                case Tag.Numbers:
                {
                    var numbers = new double[UInt32()];
                    for (int i = 0; i < numbers.Length; ++i)
                    {
                        numbers[i] = Double();
                    }
                    return numbers;
                }
                case Tag.Strings:
                {
                    var texts = new string[UInt32()];
                    for (int i = 0; i < texts.Length; ++i)
                    {
                        texts[i] = String();
                    }
                    return texts;
                }
                case Tag.Entity:
                    return new Entity(UInt32());
                case Tag.Entities:
                {
                    var entities = new Entity[UInt32()];
                    for (int i = 0; i < entities.Length; ++i)
                    {
                        entities[i] = new Entity(UInt32());
                    }
                    return entities;
                }
                case Tag.Record:
                {
                    var record = new Record();
                    uint count = UInt32();
                    for (uint i = 0; i < count; ++i)
                    {
                        string name = String();
                        record.Add(name, Value());
                    }
                    return record;
                }
                case Tag.Records:
                {
                    var records = new Record[UInt32()];
                    for (int i = 0; i < records.Length; ++i)
                    {
                        records[i] = (Record)Value()!;
                    }
                    return records;
                }
                default:
                    throw new InvalidOperationException($"unknown value tag {(byte)tag} from the engine");
            }
        }
    }

    /// <summary>Converts decoded values to the types script methods and fields declare.</summary>
    internal static class ValueConvert
    {
        /// <summary>Whether a field of this type is a script property, and its kind's name.</summary>
        /// <param name="type">The field's type.</param>
        /// <returns>"bool", "int", "number", "string", "numbers", or null when it isn't a property.</returns>
        public static string? PropertyKind(Type type)
        {
            if (type == typeof(bool))
            {
                return "bool";
            }
            if (type == typeof(int) || type == typeof(long) || type == typeof(short) || type == typeof(byte) ||
                type == typeof(uint) || type == typeof(sbyte) || type == typeof(ushort))
            {
                return "int";
            }
            if (type == typeof(float) || type == typeof(double))
            {
                return "number";
            }
            if (type == typeof(string))
            {
                return "string";
            }
            if (type == typeof(double[]) || type == typeof(float[]) || type == typeof(int[]) || type == typeof(long[]) ||
                type == typeof(Vector2) || type == typeof(Vector3) || type == typeof(Vector4))
            {
                return "numbers";
            }
            return null;
        }

        /// <summary>A field's value as the engine sees it: long, double, bool, string or double[].</summary>
        /// <param name="value">The field's value.</param>
        /// <returns>The value; null for null.</returns>
        public static object? ToEngine(object? value) => value switch
        {
            null => null,
            bool flag => flag,
            float or double => System.Convert.ToDouble(value),
            long or int or short or byte or uint or sbyte or ushort => System.Convert.ToInt64(value),
            string text => text,
            double[] numbers => numbers,
            float[] floats => Array.ConvertAll(floats, f => (double)f),
            int[] ints => Array.ConvertAll(ints, i => (double)i),
            long[] longs => Array.ConvertAll(longs, l => (double)l),
            Vector2 v => new double[] { v.X, v.Y },
            Vector3 v => new double[] { v.X, v.Y, v.Z },
            Vector4 v => new double[] { v.X, v.Y, v.Z, v.W },
            _ => null,
        };

        /// <summary>Converts a decoded value to a declared type.</summary>
        /// <param name="value">The value (from ValueReader).</param>
        /// <param name="type">The type a parameter or field declares.</param>
        /// <param name="converted">The value as that type.</param>
        /// <returns>Whether it converts.</returns>
        public static bool To(object? value, Type type, out object? converted)
        {
            converted = null;
            Type? nullable = Nullable.GetUnderlyingType(type);
            if (value == null)
            {
                if (type == typeof(Entity))
                {
                    converted = Entity.None; // a gone entity in an event
                    return true;
                }
                return !type.IsValueType || nullable != null;
            }
            Type target = nullable ?? type;
            if (target.IsInstanceOfType(value))
            {
                converted = value;
                return true;
            }
            double[]? numbers = value as double[];
            try
            {
                switch (value)
                {
                    case long or double when target == typeof(float):
                        converted = System.Convert.ToSingle(value);
                        return true;
                    case long or double when target == typeof(double):
                        converted = System.Convert.ToDouble(value);
                        return true;
                    case long or double when target == typeof(int) || target == typeof(long) || target == typeof(short) ||
                                             target == typeof(byte) || target == typeof(uint) || target == typeof(sbyte) ||
                                             target == typeof(ushort):
                    {
                        double d = System.Convert.ToDouble(value);
                        if (d != Math.Floor(d))
                        {
                            return false;
                        }
                        converted = System.Convert.ChangeType(value is long l ? l : (long)d, target);
                        return true;
                    }
                }
            }
            catch (OverflowException)
            {
                return false;
            }
            if (numbers != null)
            {
                if (target == typeof(float[]))
                {
                    converted = Array.ConvertAll(numbers, d => (float)d);
                    return true;
                }
                if (target == typeof(int[]))
                {
                    converted = Array.ConvertAll(numbers, d => (int)d);
                    return true;
                }
                if (target == typeof(long[]))
                {
                    converted = Array.ConvertAll(numbers, d => (long)d);
                    return true;
                }
                if (target == typeof(Vector2) && numbers.Length >= 2)
                {
                    converted = new Vector2((float)numbers[0], (float)numbers[1]);
                    return true;
                }
                if (target == typeof(Vector3) && numbers.Length >= 3)
                {
                    converted = new Vector3((float)numbers[0], (float)numbers[1], (float)numbers[2]);
                    return true;
                }
                if (target == typeof(Vector4) && numbers.Length >= 4)
                {
                    converted = new Vector4((float)numbers[0], (float)numbers[1], (float)numbers[2], (float)numbers[3]);
                    return true;
                }
            }
            return false;
        }
    }
}

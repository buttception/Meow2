// The types C# scripts see: the Script base class, entities, records and the exception API errors raise. The API's
// functions themselves (Scene, Input, Log, the Entity methods, ...) are generated from the engine's API table when
// the runtime starts (ApiGenerator), so they always match it.

using System;
using System.Collections.Generic;
using System.Numerics;

namespace Meow2
{
    /// <summary>
    /// The base class of every C# script. One instance is made per entity whose Script component lists the script;
    /// its public fields are the script's properties (defaults in their initialisers, overridden per entity).
    /// </summary>
    /// <remarks>
    /// The engine calls these methods when a script declares them (any access, no override needed):
    /// <c>OnStart()</c>, <c>OnFixedUpdate(float dt)</c>, <c>OnUpdate(float dt)</c>, <c>OnDestroy()</c>,
    /// <c>OnCollisionEnter(Entity other, double[] point, double[] normal)</c>, <c>OnCollisionExit(Entity other)</c>,
    /// <c>OnTriggerEnter(Entity other)</c>, <c>OnTriggerExit(Entity other)</c>, <c>OnAnimationEvent(string name)</c>,
    /// <c>OnAnimationEnd(string name)</c>, <c>OnLightning(double[] point, double strength, Entity nebula)</c>.
    /// Parameters may be left off the end.
    /// A behaviour tree calls the methods its actions and conditions name: an action <c>object Patrol(float dt, Record
    /// args)</c> (or returning string or bool) every step until it returns <c>"success"</c> or <c>"failure"</c> instead
    /// of <c>"running"</c>, with <c>PatrolStart(Record args)</c> and <c>PatrolStop(string result)</c> around it if they
    /// exist; a condition <c>bool CanSee(Record args)</c>.
    /// </remarks>
    public abstract class Script
    {
        /// <summary>The entity this instance drives.</summary>
        public Entity Entity { get; internal set; } = Entity.None;
    }

    /// <summary>
    /// An entity as scripts see it: the scene's runtime handle, checked on every use (it may have been destroyed).
    /// Its functions are extension methods generated from the API (<c>Entity.Name()</c>, <c>Entity.SetPosition(...)</c>).
    /// </summary>
    public readonly struct Entity : IEquatable<Entity>
    {
        /// <summary>Wraps a handle.</summary>
        /// <param name="handle">The scene's handle (EnTT's).</param>
        internal Entity(uint handle)
        {
            Handle = handle;
        }

        /// <summary>The scene's handle.</summary>
        public uint Handle { get; }

        /// <summary>No entity (Lua's nil): what a search that finds nothing returns.</summary>
        public static Entity None => new(uint.MaxValue);

        /// <summary>Whether this is no entity at all (an existing one may still be gone: use <c>Valid()</c>).</summary>
        public bool IsNone => Handle == uint.MaxValue;

        /// <summary>Entities are equal when their handles are.</summary>
        /// <param name="other">The other entity.</param>
        /// <returns>Whether they're the same.</returns>
        public bool Equals(Entity other) => Handle == other.Handle;

        /// <summary>Entities are equal when their handles are.</summary>
        /// <param name="obj">The other object.</param>
        /// <returns>Whether it's the same entity.</returns>
        public override bool Equals(object? obj) => obj is Entity other && Equals(other);

        /// <summary>A hash of the handle.</summary>
        /// <returns>The hash.</returns>
        public override int GetHashCode() => (int)Handle;

        /// <summary>The handle, for logs.</summary>
        /// <returns>"Entity(n)" or "Entity(none)".</returns>
        public override string ToString() => IsNone ? "Entity(none)" : $"Entity({Handle})";

        /// <summary>Same entity.</summary>
        /// <param name="a">One.</param>
        /// <param name="b">The other.</param>
        /// <returns>Whether they're equal.</returns>
        public static bool operator ==(Entity a, Entity b) => a.Equals(b);

        /// <summary>Different entities.</summary>
        /// <param name="a">One.</param>
        /// <param name="b">The other.</param>
        /// <returns>Whether they differ.</returns>
        public static bool operator !=(Entity a, Entity b) => !a.Equals(b);
    }

    /// <summary>
    /// Named values, e.g. where a ray hit (<c>entity</c>, <c>point</c>, <c>normal</c>, <c>distance</c>), or options a
    /// script passes: <c>new Record { { "bus", "ui" }, { "volume", 0.5 } }</c>.
    /// </summary>
    public sealed class Record : IEnumerable<KeyValuePair<string, object?>>
    {
        private readonly Dictionary<string, object?> m_fields = new();

        /// <summary>The field names, in the order the engine gave them.</summary>
        public IReadOnlyList<string> Names => m_names;

        private readonly List<string> m_names = new();

        /// <summary>A field's value (null when there's none).</summary>
        /// <param name="name">The field's name.</param>
        public object? this[string name] => m_fields.TryGetValue(name, out object? value) ? value : null;

        /// <summary>A field that's an entity (<c>Entity.None</c> when it isn't one).</summary>
        /// <param name="name">The field's name.</param>
        /// <returns>The entity.</returns>
        public Entity GetEntity(string name) => this[name] is Entity entity ? entity : Entity.None;

        /// <summary>A field that's a number (0 when it isn't one).</summary>
        /// <param name="name">The field's name.</param>
        /// <returns>The number.</returns>
        public double GetNumber(string name) => this[name] switch
        {
            double d => d,
            long l => l,
            _ => 0.0,
        };

        /// <summary>A field that's a list of numbers (empty when it isn't one).</summary>
        /// <param name="name">The field's name.</param>
        /// <returns>The numbers.</returns>
        public double[] GetNumbers(string name) => this[name] as double[] ?? Array.Empty<double>();

        /// <summary>A field that's a flag (false when it isn't one).</summary>
        /// <param name="name">The field's name.</param>
        /// <returns>The flag.</returns>
        public bool GetBool(string name) => this[name] is true;

        /// <summary>A field that's a text (empty when it isn't one).</summary>
        /// <param name="name">The field's name.</param>
        /// <returns>The text.</returns>
        public string GetString(string name) => this[name] as string ?? "";

        /// <summary>A field that's a list of texts (empty when it isn't one).</summary>
        /// <param name="name">The field's name.</param>
        /// <returns>The texts.</returns>
        public string[] GetStrings(string name) => this[name] as string[] ?? Array.Empty<string>();

        /// <summary>A field that's a record (null when it isn't one).</summary>
        /// <param name="name">The field's name.</param>
        /// <returns>The record.</returns>
        public Record? GetRecord(string name) => this[name] as Record;

        /// <summary>A field that's a list of records (empty when it isn't one).</summary>
        /// <param name="name">The field's name.</param>
        /// <returns>The records.</returns>
        public Record[] GetRecords(string name) => this[name] as Record[] ?? Array.Empty<Record>();

        /// <summary>Adds a field (a later one of the same name is ignored); a collection initializer calls it.</summary>
        /// <param name="name">Its name.</param>
        /// <param name="value">Its value.</param>
        public void Add(string name, object? value)
        {
            if (m_fields.TryAdd(name, value))
            {
                m_names.Add(name);
            }
        }

        /// <summary>The fields in order (what a collection initializer needs).</summary>
        /// <returns>Name and value pairs.</returns>
        public IEnumerator<KeyValuePair<string, object?>> GetEnumerator()
        {
            foreach (string name in m_names)
            {
                yield return new KeyValuePair<string, object?>(name, m_fields[name]);
            }
        }

        System.Collections.IEnumerator System.Collections.IEnumerable.GetEnumerator() => GetEnumerator();
    }

    /// <summary>
    /// What an API function throws when it fails (wrong arguments, a destroyed entity, no body, ...): the engine
    /// reports it with the script's file and line and stops the instance, as an error in Lua does.
    /// </summary>
    public sealed class ScriptException : Exception
    {
        /// <summary>An error with a message.</summary>
        /// <param name="message">What went wrong, e.g. "entity.setPosition: x must be number, not string".</param>
        public ScriptException(string message)
            : base(message)
        {
        }
    }

    /// <summary>Helpers for the lists the API passes vectors and colours as.</summary>
    public static class Vectors
    {
        /// <summary>A list of numbers as a vector (missing components are 0).</summary>
        /// <param name="values">The numbers, e.g. from <c>Entity.Position()</c>.</param>
        /// <returns>The vector.</returns>
        public static Vector3 ToVector3(this double[] values) =>
            new(values.Length > 0 ? (float)values[0] : 0F, values.Length > 1 ? (float)values[1] : 0F,
                values.Length > 2 ? (float)values[2] : 0F);
    }
}

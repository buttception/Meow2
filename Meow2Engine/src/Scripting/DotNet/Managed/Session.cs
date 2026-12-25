// One DotNetRuntime's scripts and instances (a ScriptScene's run): loading, hot reload keeping field values,
// instances, calls by name, properties.

using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace Meow2.Scripting.Hosting
{
    /// <summary>A ScriptScene run's C# scripts; the twin of LuaRuntime's state.</summary>
    internal sealed class Session : IDisposable
    {
        /// <summary>One loaded script: its code, a prototype instance holding its defaults, and its methods by name.</summary>
        private sealed class LoadedScript
        {
            public LoadedScript(ScriptLoadContext context, Type type, Script prototype, string path)
            {
                Context = context;
                Type = type;
                Prototype = prototype;
                Path = path;
            }

            public ScriptLoadContext Context { get; }
            public Type Type { get; }
            public Script Prototype { get; }
            public string Path { get; }
            public Dictionary<string, MethodInfo?> Methods { get; } = new();
        }

        /// <summary>One instance: its script and its object.</summary>
        private sealed class Instance
        {
            public Instance(UInt128 script, Script target)
            {
                Script = script;
                Target = target;
            }

            public UInt128 Script { get; }
            public Script Target { get; set; }
        }

        private readonly Dictionary<UInt128, LoadedScript> m_scripts = new();
        private readonly Dictionary<uint, Instance> m_instances = new();
        private uint m_nextHandle = 1;
        private uint m_generation;

        public Session(Host host, IntPtr runtime)
        {
            Host = host;
            Runtime = runtime;
        }

        /// <summary>The host (compiler, API).</summary>
        public Host Host { get; }

        /// <summary>The native DotNetRuntime, passed back to CallApi.</summary>
        public IntPtr Runtime { get; }

        /// <summary>Encodes API arguments (reused).</summary>
        public ValueWriter ArgumentWriter { get; } = new();

        /// <summary>Compiles a script and makes it the script's code; its instances move to the new code with their
        ///     field values (hot reload). The code loaded before stays when this fails.</summary>
        /// <param name="id">The script asset.</param>
        /// <param name="path">Its path.</param>
        /// <param name="text">Its source.</param>
        /// <returns>Null, or why it didn't load.</returns>
        public string? Load(UInt128 id, string path, string text)
        {
            CompileResult compiled = Host.Tools().Compile($"Meow2.Script.{id:x32}.{m_generation + 1}", path, text);
            return compiled.Image == null ? compiled.Error : LoadImage(id, path, compiled.Image);
        }

        /// <summary>Loads a compiled script and makes it the script's code: its instances move to it (Load without
        ///     compiling; a packed game's scripts).</summary>
        /// <param name="id">The script's AssetId.</param>
        /// <param name="path">Its path, for messages.</param>
        /// <param name="image">Its assembly (compiled against this host's API).</param>
        /// <returns>Null, or why it didn't load.</returns>
        public string? LoadImage(UInt128 id, string path, byte[] image)
        {
            var context = new ScriptLoadContext($"Meow2.Script.{id:x32}.{++m_generation}", collectible: true,
                                                Host.ApiAssembly);
            LoadedScript loaded;
            try
            {
                Assembly assembly = context.LoadFromStream(new MemoryStream(image));
                Type? type = Host.ScriptType(assembly, path, out string? error);
                if (type == null)
                {
                    context.Unload();
                    return error;
                }
                using (Native.Enter(this))
                {
                    loaded = new LoadedScript(context, type, Host.Create(type), path);
                }
            }
            catch (Exception exception)
            {
                context.Unload();
                return Host.Describe(exception, path);
            }
            if (m_scripts.TryGetValue(id, out LoadedScript? old))
            {
                foreach (Instance instance in m_instances.Values.Where(i => i.Script == id))
                {
                    instance.Target = Migrate(instance.Target, loaded.Type);
                }
                old.Context.Unload(); // collected once nothing holds its objects
            }
            m_scripts[id] = loaded;
            return null;
        }

        /// <summary>A new object of a script's new class with the old one's field values, by name, where they fit.</summary>
        private Script Migrate(Script old, Type type)
        {
            Script target;
            try
            {
                using (Native.Enter(this))
                {
                    target = Host.Create(type); // new fields get their initialisers
                }
            }
            catch (Exception)
            {
                target = (Script)RuntimeHelpers.GetUninitializedObject(type);
            }
            target.Entity = old.Entity;
            foreach (FieldInfo field in Fields(type))
            {
                FieldInfo? before = Fields(old.GetType()).FirstOrDefault(f => f.Name == field.Name);
                if (before == null)
                {
                    continue;
                }
                object? value = before.GetValue(old);
                // Only values the new field can hold: framework types; the old version's own types can't move.
                if (value == null ? !field.FieldType.IsValueType : field.FieldType.IsInstanceOfType(value))
                {
                    field.SetValue(target, value);
                }
            }
            return target;
        }

        /// <summary>The instance fields a script class declares (and its bases up to Meow2.Script).</summary>
        private static IEnumerable<FieldInfo> Fields(Type type)
        {
            for (Type? t = type; t != null && t != typeof(Script); t = t.BaseType)
            {
                foreach (FieldInfo field in t.GetFields(BindingFlags.Instance | BindingFlags.Public |
                                                        BindingFlags.NonPublic | BindingFlags.DeclaredOnly))
                {
                    yield return field; // auto properties' backing fields too: their state moves with them

                }
            }
        }

        /// <summary>Makes an instance of a loaded script.</summary>
        /// <param name="id">The script.</param>
        /// <param name="entity">The entity it drives.</param>
        /// <param name="error">Why it failed.</param>
        /// <returns>Its handle, or 0.</returns>
        public uint Instantiate(UInt128 id, uint entity, out string? error)
        {
            if (!m_scripts.TryGetValue(id, out LoadedScript? script))
            {
                error = "the script isn't loaded";
                return 0;
            }
            try
            {
                Script target;
                using (Native.Enter(this))
                {
                    target = Host.Create(script.Type);
                }
                target.Entity = new Entity(entity);
                uint handle = m_nextHandle++;
                m_instances[handle] = new Instance(id, target);
                error = null;
                return handle;
            }
            catch (Exception exception)
            {
                error = Host.Describe(exception, script.Path);
                return 0;
            }
        }

        /// <summary>Calls a script function by its engine name ("onUpdate" calls OnUpdate); nothing when the class
        ///     has none. Arguments past the method's parameters are dropped.</summary>
        /// <param name="handle">The instance.</param>
        /// <param name="function">The function's engine name.</param>
        /// <param name="arguments">Decoded arguments.</param>
        /// <param name="result">What it returned; null for a void method.</param>
        /// <param name="found">Whether the class has the function.</param>
        /// <returns>Null, or the error (with path and line).</returns>
        public string? Call(uint handle, string function, object?[] arguments, out object? result, out bool found)
        {
            result = null;
            found = false;
            if (!m_instances.TryGetValue(handle, out Instance? instance) ||
                !m_scripts.TryGetValue(instance.Script, out LoadedScript? script))
            {
                return null;
            }
            Script target = instance.Target;
            if (!script.Methods.TryGetValue(function, out MethodInfo? method))
            {
                string name = ApiGenerator.Pascal(function);
                method = target.GetType()
                    .GetMethods(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic)
                    .Where(m => m.Name == name && !m.IsGenericMethodDefinition && m.GetParameters().Length <= arguments.Length)
                    .OrderByDescending(m => m.GetParameters().Length)
                    .FirstOrDefault();
                script.Methods[function] = method;
            }
            if (method == null)
            {
                return null;
            }
            found = true;
            ParameterInfo[] parameters = method.GetParameters();
            var values = new object?[parameters.Length];
            for (int i = 0; i < parameters.Length; ++i)
            {
                if (!ValueConvert.To(arguments[i], parameters[i].ParameterType, out values[i]))
                {
                    return $"{script.Path}: {method.Name} can't take {arguments[i]?.GetType().Name ?? "nil"} as " +
                           $"its {parameters[i].Name} ({parameters[i].ParameterType.Name})";
                }
            }
            try
            {
                using (Native.Enter(this))
                {
                    result = method.Invoke(target, values);
                }
                return null;
            }
            catch (Exception exception)
            {
                return Host.Describe(exception, script.Path);
            }
        }

        /// <summary>A property's default (the prototype's field), when the script has that property.</summary>
        public bool ModuleValue(UInt128 id, string name, out object? value)
        {
            value = null;
            if (!m_scripts.TryGetValue(id, out LoadedScript? script))
            {
                return false;
            }
            FieldInfo? field = Host.Properties(script.Type).FirstOrDefault(f => f.Name == name);
            if (field == null)
            {
                return false;
            }
            value = Host.PropertyValue(field, script.Prototype);
            return value != null;
        }

        /// <summary>Sets an instance's field (a property override); values that don't fit are ignored.</summary>
        public void SetField(uint handle, string name, object? value)
        {
            if (!m_instances.TryGetValue(handle, out Instance? instance))
            {
                return;
            }
            FieldInfo? field = Host.Properties(instance.Target.GetType()).FirstOrDefault(f => f.Name == name);
            if (field != null && ValueConvert.To(value, field.FieldType, out object? converted))
            {
                field.SetValue(instance.Target, converted);
            }
        }

        /// <summary>Drops an instance.</summary>
        public void Release(uint handle) => m_instances.Remove(handle);

        /// <summary>Drops everything and unloads the scripts' code.</summary>
        public void Dispose()
        {
            m_instances.Clear();
            foreach (LoadedScript script in m_scripts.Values)
            {
                script.Context.Unload();
            }
            m_scripts.Clear();
        }
    }
}

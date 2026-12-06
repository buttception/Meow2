// The host the engine creates once per DotNetLibrary: the compiler, the generated API assembly, and describing a
// script's properties without a scene.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using Microsoft.CodeAnalysis;

[assembly: InternalsVisibleTo("Meow2.Api")]

namespace Meow2.Scripting.Hosting
{
    /// <summary>
    /// Where generated and script assemblies load: it hands out this assembly (so `Meow2.Script` is the one type the
    /// host knows) and the generated API, and leaves the framework to the default context. Script contexts are
    /// collectible, so a reloaded script's old code can be unloaded.
    /// </summary>
    internal sealed class ScriptLoadContext : AssemblyLoadContext
    {
        private readonly Assembly? m_api;

        public ScriptLoadContext(string name, bool collectible, Assembly? api)
            : base(name, collectible)
        {
            m_api = api;
        }

        protected override Assembly? Load(AssemblyName name) => name.Name switch
        {
            "Meow2.Scripting" => typeof(Script).Assembly,
            "Meow2.Api" => m_api,
            _ => null,
        };
    }

    /// <summary>The compiler and the generated API; one per DotNetLibrary.</summary>
    internal sealed class Host
    {
        private Host(NativeApi api, Compiler compiler, List<ApiFunction> functions, Assembly apiAssembly,
                     MetadataReference apiReference)
        {
            Api = api;
            Compiler = compiler;
            Functions = functions;
            ApiAssembly = apiAssembly;
            ApiReference = apiReference;
        }

        /// <summary>The native functions (CallApi, Write).</summary>
        public NativeApi Api { get; }

        /// <summary>Compiles scripts.</summary>
        public Compiler Compiler { get; }

        /// <summary>The engine's API table.</summary>
        public List<ApiFunction> Functions { get; }

        /// <summary>The generated bindings, loaded.</summary>
        public Assembly ApiAssembly { get; }

        /// <summary>The generated bindings, for compiling scripts against.</summary>
        public MetadataReference ApiReference { get; }

        /// <summary>Generates and compiles the API's bindings.</summary>
        /// <param name="api">The native functions.</param>
        /// <param name="description">The engine's API table, encoded.</param>
        /// <param name="error">Why it failed (a bug: the generated source didn't compile).</param>
        /// <returns>The host, or null.</returns>
        public static Host? Create(NativeApi api, ReadOnlySpan<byte> description, out string? error)
        {
            List<ApiFunction> functions = ApiGenerator.Read(description);
            var compiler = new Compiler();
            CompileResult compiled = compiler.Compile("Meow2.Api", "<Meow2 API>", ApiGenerator.Generate(functions),
                                                      Array.Empty<MetadataReference>(), usings: false);
            if (compiled.Image == null)
            {
                error = "the generated C# API doesn't compile:\n" + compiled.Error;
                return null;
            }
            var context = new ScriptLoadContext("Meow2.Api", collectible: false, api: null);
            Assembly assembly = context.LoadFromStream(new MemoryStream(compiled.Image));
            error = null;
            return new Host(api, compiler, functions, assembly, MetadataReference.CreateFromImage(compiled.Image));
        }

        /// <summary>The script class of a compiled script: the one deriving from Meow2.Script, preferably named after
        ///     the file.</summary>
        /// <param name="assembly">The script's assembly.</param>
        /// <param name="path">Its path.</param>
        /// <param name="error">Why there's none.</param>
        /// <returns>The class, or null.</returns>
        public static Type? ScriptType(Assembly assembly, string path, out string? error)
        {
            List<Type> types = assembly.GetTypes()
                .Where(t => t.IsClass && !t.IsAbstract && typeof(Script).IsAssignableFrom(t))
                .ToList();
            string stem = Path.GetFileNameWithoutExtension(path);
            Type? type = types.FirstOrDefault(t => t.Name == stem) ?? (types.Count == 1 ? types[0] : null);
            error = null;
            if (type == null)
            {
                error = types.Count == 0
                    ? $"{path}: no class derives from Meow2.Script"
                    : $"{path}: several classes derive from Meow2.Script; name the script's one {stem}";
            }
            else if (type.GetConstructor(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic,
                                         Type.EmptyTypes) == null)
            {
                error = $"{path}: {type.Name} needs a constructor without parameters";
                type = null;
            }
            return type;
        }

        /// <summary>Makes an instance of a script class (its field initialisers and constructor run).</summary>
        public static Script Create(Type type) => (Script)Activator.CreateInstance(type, nonPublic: true)!;

        /// <summary>The fields of a script class that are properties: public, writable, not static, of a property
        ///     kind, not starting with `_`.</summary>
        public static IEnumerable<FieldInfo> Properties(Type type) =>
            type.GetFields(BindingFlags.Instance | BindingFlags.Public)
                .Where(f => !f.IsInitOnly && !f.Name.StartsWith('_') && ValueConvert.PropertyKind(f.FieldType) != null);

        /// <summary>A property's value as the engine sees it (text for a null string).</summary>
        public static object? PropertyValue(FieldInfo field, Script instance)
        {
            object? value = ValueConvert.ToEngine(field.GetValue(instance));
            return value == null && field.FieldType == typeof(string) ? "" : value;
        }

        /// <summary>An exception as `path:line: message` (the line of the innermost frame in the script).</summary>
        /// <param name="error">The exception.</param>
        /// <param name="path">The script's path.</param>
        /// <returns>The message.</returns>
        public static string Describe(Exception error, string path)
        {
            while (error is TargetInvocationException { InnerException: { } inner })
            {
                error = inner;
            }
            int line = 0;
            foreach (StackFrame frame in new StackTrace(error, true).GetFrames())
            {
                if (frame.GetFileName() == path && frame.GetFileLineNumber() > 0)
                {
                    line = frame.GetFileLineNumber();
                    break;
                }
            }
            string message = error is ScriptException ? error.Message : $"{error.GetType().Name}: {error.Message}";
            return line > 0 ? $"{path}:{line}: {message}" : $"{path}: {message}";
        }

        /// <summary>A script's properties, from a throwaway instance (no session: the API refuses).</summary>
        /// <param name="path">Its path.</param>
        /// <param name="text">Its source.</param>
        /// <param name="error">Why it doesn't load.</param>
        /// <returns>The properties sorted by name, or null.</returns>
        public List<(string Name, object? Value)>? Describe(string path, string text, out string? error)
        {
            CompileResult compiled = Compiler.Compile("Meow2.Describe", path, text, new[] { ApiReference });
            if (compiled.Image == null)
            {
                error = compiled.Error;
                return null;
            }
            var context = new ScriptLoadContext("Meow2.Describe", collectible: true, ApiAssembly);
            try
            {
                Assembly assembly = context.LoadFromStream(new MemoryStream(compiled.Image));
                Type? type = ScriptType(assembly, path, out error);
                if (type == null)
                {
                    return null;
                }
                Script instance;
                using (Native.Enter(null))
                {
                    instance = Create(type);
                }
                return Properties(type)
                    .Select(f => (f.Name, PropertyValue(f, instance)))
                    .OrderBy(p => p.Name, StringComparer.Ordinal)
                    .ToList();
            }
            catch (Exception exception)
            {
                error = Describe(exception, path);
                return null;
            }
            finally
            {
                context.Unload();
            }
        }
    }
}

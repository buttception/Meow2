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

    /// <summary>The generated API and, when something is compiled, the compiler; one per DotNetLibrary.</summary>
    /// <remarks>
    /// Roslyn is reached only through <see cref="Tools"/>, a method of its own, so a host made from a precompiled API
    /// (a packed game) never loads Roslyn's assemblies: the runtime loads an assembly when a method that uses one of
    /// its types is first compiled, and nothing on that path uses them.
    /// </remarks>
    internal sealed class Host
    {
        /// <summary>The key of the assembly attribute holding the hash of the API table an API assembly was made
        ///     from.</summary>
        private const string c_hashKey = "Meow2.ApiHash";

        private CompileTools? m_tools;

        private Host(NativeApi api, List<ApiFunction> functions, Assembly apiAssembly, byte[] apiImage)
        {
            Api = api;
            Functions = functions;
            ApiAssembly = apiAssembly;
            ApiImage = apiImage;
        }

        /// <summary>The native functions (CallApi, Write).</summary>
        public NativeApi Api { get; }

        /// <summary>The engine's API table.</summary>
        public List<ApiFunction> Functions { get; }

        /// <summary>The generated bindings, loaded.</summary>
        public Assembly ApiAssembly { get; }

        /// <summary>The generated bindings' assembly, as bytes (what a packed game ships).</summary>
        public byte[] ApiImage { get; }

        /// <summary>Whether Roslyn's assemblies are loaded in this process (a packed game's host never loads them).</summary>
        public static bool CompilerLoaded() => AppDomain.CurrentDomain.GetAssemblies()
            .Any(a => a.GetName().Name?.StartsWith("Microsoft.CodeAnalysis", StringComparison.Ordinal) == true);

        /// <summary>The API table's hash, as the API assembly records it.</summary>
        private static string Hash(ReadOnlySpan<byte> description) =>
            Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(description));

        /// <summary>Generates and compiles the API's bindings.</summary>
        /// <param name="api">The native functions.</param>
        /// <param name="description">The engine's API table, encoded.</param>
        /// <param name="error">Why it failed (a bug: the generated source didn't compile).</param>
        /// <returns>The host, or null.</returns>
        public static Host? Create(NativeApi api, ReadOnlySpan<byte> description, out string? error)
        {
            List<ApiFunction> functions = ApiGenerator.Read(description);
            var tools = new CompileTools();
            byte[]? image = tools.CompileApi(ApiGenerator.Generate(functions),
                                             $"[assembly: System.Reflection.AssemblyMetadata(\"{c_hashKey}\", " +
                                                 $"\"{Hash(description)}\")]\n",
                                             out error);
            if (image == null)
            {
                return null;
            }
            var context = new ScriptLoadContext("Meow2.Api", collectible: false, api: null);
            Assembly assembly = context.LoadFromStream(new MemoryStream(image));
            var host = new Host(api, functions, assembly, image);
            host.m_tools = tools.WithApi(image);
            return host;
        }

        /// <summary>A host on an API assembly compiled before (by a packer): nothing is compiled.</summary>
        /// <param name="api">The native functions.</param>
        /// <param name="description">The engine's API table, encoded.</param>
        /// <param name="image">The API assembly (ApiImage of a host made by Create()).</param>
        /// <param name="error">Why not: it isn't an API assembly, or it was made from another API table (another
        ///     engine version).</param>
        /// <returns>The host, or null.</returns>
        public static Host? CreateFromImage(NativeApi api, ReadOnlySpan<byte> description, byte[] image,
                                            out string? error)
        {
            List<ApiFunction> functions = ApiGenerator.Read(description);
            var context = new ScriptLoadContext("Meow2.Api", collectible: false, api: null);
            Assembly assembly;
            try
            {
                assembly = context.LoadFromStream(new MemoryStream(image));
            }
            catch (BadImageFormatException)
            {
                error = "the packed C# API isn't an assembly";
                return null;
            }
            string? hash = assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
                .FirstOrDefault(a => a.Key == c_hashKey)?.Value;
            if (hash != Hash(description))
            {
                error = "the packed C# scripts were compiled by another engine version; pack the game again";
                return null;
            }
            error = null;
            return new Host(api, functions, assembly, image);
        }

        /// <summary>The compiler, made on first use (with Roslyn: never call it in a packed game).</summary>
        public CompileTools Tools() => m_tools ??= new CompileTools().WithApi(ApiImage);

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
            CompileResult compiled = Tools().Compile("Meow2.Describe", path, text);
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

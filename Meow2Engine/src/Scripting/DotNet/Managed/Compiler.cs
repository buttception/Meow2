// Compiles C# in memory with Roslyn: the generated API once per host, then each script on its own, with the line
// numbers kept (an embedded PDB), so errors and exceptions say `path:line`.

using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.Emit;
using Microsoft.CodeAnalysis.Text;

namespace Meow2.Scripting.Hosting
{
    /// <summary>A compiled assembly's image, or the errors that stopped it.</summary>
    internal sealed record CompileResult(byte[]? Image, string? Error);

    /// <summary>Roslyn with the references scripts get: the framework, Meow2.Scripting and the generated API.</summary>
    internal sealed class Compiler
    {
        /// <summary>The usings every script has, so a script starts with its class.</summary>
        private const string c_globalUsings =
            "global using System;\nglobal using System.Collections.Generic;\nglobal using System.Linq;\n" +
            "global using System.Numerics;\nglobal using Meow2;\n";

        private readonly List<MetadataReference> m_references;
        private readonly CSharpParseOptions m_parse = new(LanguageVersion.Latest);

        /// <summary>The framework's assemblies (the runtime's trusted platform list) and this one.</summary>
        public Compiler()
        {
            m_references = new List<MetadataReference>();
            string paths = AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") as string ?? "";
            foreach (string path in paths.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries))
            {
                string name = Path.GetFileNameWithoutExtension(path);
                // The framework only: its System.* assemblies, the facades and the core library.
                if (name.StartsWith("System", StringComparison.Ordinal) || name is "mscorlib" or "netstandard")
                {
                    m_references.Add(MetadataReference.CreateFromFile(path));
                }
            }
            m_references.Add(MetadataReference.CreateFromFile(typeof(Script).Assembly.Location));
        }

        /// <summary>Compiles one assembly.</summary>
        /// <param name="assemblyName">Its name (the generated API's is "Meow2.Api", which may see this assembly's
        ///     internals).</param>
        /// <param name="path">The source's path, for errors and line numbers.</param>
        /// <param name="text">The source.</param>
        /// <param name="extra">More references (the API, for scripts).</param>
        /// <param name="usings">Whether to add the global usings.</param>
        /// <param name="attributes">More source compiled beside it (assembly attributes), or null.</param>
        /// <returns>The image, or the first errors as `path:line: error CSxxxx: message` lines.</returns>
        public CompileResult Compile(string assemblyName, string path, string text, IEnumerable<MetadataReference> extra,
                                     bool usings = true, string? attributes = null)
        {
            var trees = new List<SyntaxTree>
            {
                CSharpSyntaxTree.ParseText(SourceText.From(text, Encoding.UTF8), m_parse, path),
            };
            if (attributes != null)
            {
                trees.Add(CSharpSyntaxTree.ParseText(SourceText.From(attributes, Encoding.UTF8), m_parse,
                                                     "<assembly attributes>"));
            }
            if (usings)
            {
                trees.Add(CSharpSyntaxTree.ParseText(SourceText.From(c_globalUsings, Encoding.UTF8), m_parse,
                                                     "<global usings>"));
            }
            var options = new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary,
                                                       optimizationLevel: OptimizationLevel.Debug,
                                                       nullableContextOptions: NullableContextOptions.Enable,
                                                       allowUnsafe: false);
            CSharpCompilation compilation =
                CSharpCompilation.Create(assemblyName, trees, m_references.Concat(extra), options);
            using var image = new MemoryStream();
            EmitResult emitted =
                compilation.Emit(image, options: new EmitOptions(debugInformationFormat: DebugInformationFormat.Embedded));
            if (emitted.Success)
            {
                return new CompileResult(image.ToArray(), null);
            }
            List<Diagnostic> errors = emitted.Diagnostics.Where(d => d.Severity == DiagnosticSeverity.Error)
                .OrderBy(d => d.Location.SourceSpan.Start)
                .ToList();
            const int c_shown = 5;
            IEnumerable<string> lines = errors.Take(c_shown).Select(Format);
            string message = string.Join("\n", lines);
            if (errors.Count > c_shown)
            {
                message += $"\n(and {errors.Count - c_shown} more errors)";
            }
            return new CompileResult(null, message);
        }

        /// <summary>A diagnostic as `path:line: error CSxxxx: message`.</summary>
        private static string Format(Diagnostic diagnostic)
        {
            FileLinePositionSpan span = diagnostic.Location.GetMappedLineSpan();
            string where = span.IsValid ? $"{span.Path}:{span.StartLinePosition.Line + 1}: " : "";
            return $"{where}error {diagnostic.Id}: {diagnostic.GetMessage(System.Globalization.CultureInfo.InvariantCulture)}";
        }
    }

    /// <summary>The compiler and the API to compile scripts against: everything that needs Roslyn, so only code that
    ///     compiles loads it (Host.Tools()).</summary>
    internal sealed class CompileTools
    {
        private readonly Compiler m_compiler = new();
        private MetadataReference? m_api;

        /// <summary>Compiles the generated API.</summary>
        /// <param name="source">The generated bindings.</param>
        /// <param name="attributes">Assembly attributes to add (the API table's hash).</param>
        /// <param name="error">Why it didn't compile (a bug).</param>
        /// <returns>The assembly's image, or null.</returns>
        public byte[]? CompileApi(string source, string attributes, out string? error)
        {
            CompileResult compiled = m_compiler.Compile("Meow2.Api", "<Meow2 API>", source,
                                                        Array.Empty<MetadataReference>(), usings: false, attributes);
            error = compiled.Image == null ? "the generated C# API doesn't compile:\n" + compiled.Error : null;
            return compiled.Image;
        }

        /// <summary>Sets the API scripts are compiled against.</summary>
        /// <param name="image">The API assembly.</param>
        /// <returns>This.</returns>
        public CompileTools WithApi(byte[] image)
        {
            m_api = MetadataReference.CreateFromImage(image);
            return this;
        }

        /// <summary>Compiles a script against the API.</summary>
        /// <param name="assemblyName">The assembly's name.</param>
        /// <param name="path">The script's path (kept for line numbers).</param>
        /// <param name="text">Its source.</param>
        /// <returns>The image, or the errors.</returns>
        public CompileResult Compile(string assemblyName, string path, string text) =>
            m_compiler.Compile(assemblyName, path, text, new[] { m_api! });
    }
}

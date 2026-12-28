// Generates the C# bindings of the engine's API table (scriptApi()): a static class per module (Scene, Input, Time,
// Log, Physics, Physics2D) and extension methods for the entity module, each calling Native.Call with its index. So
// a function added to the table reaches C# without touching this host (techstack §3).

using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;

namespace Meow2.Scripting.Hosting
{
    /// <summary>One parameter of an API function, as the engine described it.</summary>
    internal sealed record ApiParam(string Name, byte Kind, bool Optional);

    /// <summary>One API function, as the engine described it (DotNetValues.cpp encodes the table).</summary>
    internal sealed record ApiFunction(string Module, string Name, string Description, byte Result,
                                       IReadOnlyList<ApiParam> Params);

    /// <summary>Reads the engine's API table and writes its C# bindings.</summary>
    internal static class ApiGenerator
    {
        // The ValueKind numbers of ScriptApi.h.
        private const byte c_nil = 0, c_bool = 1, c_int = 2, c_number = 3, c_string = 4, c_numbers = 5, c_strings = 6,
                           c_entity = 7, c_entities = 8, c_record = 9, c_records = 10;

        /// <summary>Reads the table: a count, then per function its module, name, description, result kind and
        ///     parameters (name, kind, optional).</summary>
        /// <param name="data">The encoded table.</param>
        /// <returns>The functions, in the table's order (their index is their position).</returns>
        public static List<ApiFunction> Read(ReadOnlySpan<byte> data)
        {
            var reader = new ValueReader(data);
            uint count = reader.UInt32();
            var functions = new List<ApiFunction>((int)count);
            for (uint i = 0; i < count; ++i)
            {
                string module = reader.String();
                string name = reader.String();
                string description = reader.String();
                byte result = reader.Byte();
                uint paramCount = reader.UInt32();
                var parameters = new List<ApiParam>((int)paramCount);
                for (uint p = 0; p < paramCount; ++p)
                {
                    string paramName = reader.String();
                    byte kind = reader.Byte();
                    bool optional = reader.Byte() != 0;
                    parameters.Add(new ApiParam(paramName, kind, optional));
                }
                functions.Add(new ApiFunction(module, name, description, result, parameters));
            }
            return functions;
        }

        /// <summary>A name in PascalCase: "findById" → "FindById", "physics2d" → "Physics2D".</summary>
        public static string Pascal(string name)
        {
            var text = new StringBuilder(name.Length);
            for (int i = 0; i < name.Length; ++i)
            {
                char c = name[i];
                bool upper = i == 0 || char.IsDigit(name[i - 1]);
                text.Append(upper ? char.ToUpperInvariant(c) : c);
            }
            return text.ToString();
        }

        private static string ParamType(ApiParam param)
        {
            string type = param.Kind switch
            {
                c_bool => "bool",
                c_int => "long",
                c_number => "double",
                c_string => "string",
                c_numbers => "double[]",
                c_strings => "string[]",
                c_entity => "global::Meow2.Entity",
                c_entities => "global::Meow2.Entity[]",
                c_record => "global::Meow2.Record",
                c_records => "global::Meow2.Record[]",
                _ => "object",
            };
            return param.Optional || param.Kind is not (c_bool or c_int or c_number or c_entity) ? type + "?" : type;
        }

        private static string ResultType(byte kind) => kind switch
        {
            c_nil => "void",
            c_bool => "bool",
            c_int => "long",
            c_number => "double",
            c_string => "string",
            c_numbers => "double[]",
            c_strings => "string[]",
            c_entity => "global::Meow2.Entity",
            c_entities => "global::Meow2.Entity[]",
            c_record => "global::Meow2.Record?",
            c_records => "global::Meow2.Record[]",
            _ => "object?",
        };

        private static string ResultConversion(byte kind, string call) => kind switch
        {
            c_nil => call + ";",
            c_bool => $"return {call} is true;",
            c_int => $"return global::Meow2.Scripting.Hosting.Native.AsInt({call});",
            c_number => $"return global::Meow2.Scripting.Hosting.Native.AsNumber({call});",
            c_string => $"return {call} as string ?? \"\";",
            c_numbers => $"return {call} as double[] ?? global::System.Array.Empty<double>();",
            c_strings => $"return {call} as string[] ?? global::System.Array.Empty<string>();",
            c_entity => $"return global::Meow2.Scripting.Hosting.Native.AsEntity({call});",
            c_entities => $"return {call} as global::Meow2.Entity[] ?? global::System.Array.Empty<global::Meow2.Entity>();",
            c_record => $"return {call} as global::Meow2.Record;",
            c_records => $"return {call} as global::Meow2.Record[] ?? global::System.Array.Empty<global::Meow2.Record>();",
            _ => $"return {call};",
        };

        private static string Escape(string text) =>
            text.Replace("&", "&amp;").Replace("<", "&lt;").Replace(">", "&gt;");

        /// <summary>The C# source of the bindings.</summary>
        /// <param name="functions">The table (Read()).</param>
        /// <returns>One compilation unit in namespace Meow2.</returns>
        public static string Generate(IReadOnlyList<ApiFunction> functions)
        {
            var source = new StringBuilder();
            source.AppendLine("#nullable enable");
            source.AppendLine("namespace Meow2");
            source.AppendLine("{");
            foreach (IGrouping<string, (ApiFunction Function, int Index)> module in functions
                         .Select((function, index) => (function, index))
                         .GroupBy(entry => entry.function.Module))
            {
                bool entity = module.Key == "entity";
                string className = entity ? "EntityFunctions" : Pascal(module.Key);
                source.AppendLine($"    /// <summary>The engine's `{module.Key}` functions.</summary>");
                source.AppendLine($"    public static class {className}");
                source.AppendLine("    {");
                foreach ((ApiFunction function, int index) in module)
                {
                    var parameters = new List<string>();
                    var arguments = new List<string>();
                    for (int p = 0; p < function.Params.Count; ++p)
                    {
                        ApiParam param = function.Params[p];
                        string declaration = $"{ParamType(param)} @{param.Name}";
                        if (entity && p == 0)
                        {
                            declaration = "this " + declaration;
                        }
                        if (param.Optional)
                        {
                            declaration += " = null";
                        }
                        parameters.Add(declaration);
                        arguments.Add("@" + param.Name);
                    }
                    // An explicit array: a lone string[] argument would otherwise be spread as `params`.
                    string call = $"global::Meow2.Scripting.Hosting.Native.Call({index}, new object?[] {{ " +
                                  string.Join(", ", arguments) + " })";
                    source.AppendLine($"        /// <summary>{Escape(function.Description)}</summary>");
                    source.AppendLine(
                        $"        public static {ResultType(function.Result)} {Pascal(function.Name)}({string.Join(", ", parameters)})");
                    source.AppendLine("        {");
                    source.AppendLine($"            {ResultConversion(function.Result, call)}");
                    source.AppendLine("        }");
                }
                source.AppendLine("    }");
            }
            source.AppendLine("}");
            return source.ToString();
        }
    }
}

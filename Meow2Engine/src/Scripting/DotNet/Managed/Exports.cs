// The entry points the engine calls (DotNetHost.cpp gets them through hostfxr's
// load_assembly_and_get_function_pointer). Every one catches everything: an exception must never cross into native
// code. Text arrives as UTF-8 with a length; results and errors go to a native sink through NativeApi.Write.

using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

namespace Meow2.Scripting.Hosting
{
    /// <summary>The functions the engine calls; not for scripts (they can't call them: they're native entry points).</summary>
    public static unsafe class Exports
    {
        private static T Target<T>(IntPtr handle)
            where T : class => (T)GCHandle.FromIntPtr(handle).Target!;

        private static string Text(byte* data, int length) => Encoding.UTF8.GetString(data, length);

        private static UInt128 Id(ulong high, ulong low) => new(high, low);

        /// <summary>Creates a host: reads the API table, generates and compiles its C# bindings.</summary>
        /// <param name="api">A NativeApi.</param>
        /// <param name="description">The encoded API table.</param>
        /// <param name="length">Its bytes.</param>
        /// <param name="sink">Receives the error.</param>
        /// <returns>The host's handle, or 0.</returns>
        [UnmanagedCallersOnly]
        public static IntPtr CreateHost(IntPtr api, byte* description, int length, IntPtr sink)
        {
            NativeApi native = *(NativeApi*)api;
            try
            {
                Host? host = Host.Create(native, new ReadOnlySpan<byte>(description, length), out string? error);
                if (host == null)
                {
                    Native.Write(native, sink, error ?? "the host couldn't start");
                    return IntPtr.Zero;
                }
                return GCHandle.ToIntPtr(GCHandle.Alloc(host));
            }
            catch (Exception exception)
            {
                Native.Write(native, sink, exception.ToString());
                return IntPtr.Zero;
            }
        }

        /// <summary>Frees a host's handle.</summary>
        /// <param name="host">The host.</param>
        [UnmanagedCallersOnly]
        public static void DestroyHost(IntPtr host)
        {
            try
            {
                GCHandle.FromIntPtr(host).Free();
            }
            catch (Exception)
            {
                // Nothing to report to: the handle was bad, which is the native side's bug.
            }
        }

        /// <summary>Creates a session (a DotNetRuntime's scripts).</summary>
        /// <param name="host">The host.</param>
        /// <param name="runtime">The DotNetRuntime, passed back to CallApi.</param>
        /// <returns>The session's handle, or 0.</returns>
        [UnmanagedCallersOnly]
        public static IntPtr CreateSession(IntPtr host, IntPtr runtime)
        {
            try
            {
                return GCHandle.ToIntPtr(GCHandle.Alloc(new Session(Target<Host>(host), runtime)));
            }
            catch (Exception)
            {
                return IntPtr.Zero;
            }
        }

        /// <summary>Drops a session's scripts and frees its handle.</summary>
        /// <param name="session">The session.</param>
        [UnmanagedCallersOnly]
        public static void DestroySession(IntPtr session)
        {
            try
            {
                GCHandle handle = GCHandle.FromIntPtr(session);
                ((Session)handle.Target!).Dispose();
                handle.Free();
            }
            catch (Exception)
            {
                // As DestroyHost.
            }
        }

        /// <summary>Compiles and loads a script (Session.Load).</summary>
        /// <param name="session">The session.</param>
        /// <param name="high">The script's AssetId, high half.</param>
        /// <param name="low">Its low half.</param>
        /// <param name="path">Its path (UTF-8).</param>
        /// <param name="pathLength">The path's bytes.</param>
        /// <param name="text">Its source (UTF-8).</param>
        /// <param name="textLength">The source's bytes.</param>
        /// <param name="sink">Receives the error.</param>
        /// <returns>1 when it loaded, 0 otherwise.</returns>
        [UnmanagedCallersOnly]
        public static int Load(IntPtr session, ulong high, ulong low, byte* path, int pathLength, byte* text,
                               int textLength, IntPtr sink)
        {
            var target = Target<Session>(session);
            string scriptPath = Text(path, pathLength);
            try
            {
                string? error = target.Load(Id(high, low), scriptPath, Text(text, textLength));
                if (error == null)
                {
                    return 1;
                }
                Native.Write(target.Host.Api, sink, error);
            }
            catch (Exception exception)
            {
                Native.Write(target.Host.Api, sink, Host.Describe(exception, scriptPath));
            }
            return 0;
        }

        /// <summary>Makes an instance (Session.Instantiate).</summary>
        /// <param name="session">The session.</param>
        /// <param name="high">The script's AssetId, high half.</param>
        /// <param name="low">Its low half.</param>
        /// <param name="entity">The entity's handle.</param>
        /// <param name="sink">Receives the error.</param>
        /// <returns>The instance's handle, or 0.</returns>
        [UnmanagedCallersOnly]
        public static uint Instantiate(IntPtr session, ulong high, ulong low, uint entity, IntPtr sink)
        {
            var target = Target<Session>(session);
            try
            {
                uint handle = target.Instantiate(Id(high, low), entity, out string? error);
                if (handle == 0)
                {
                    Native.Write(target.Host.Api, sink, error ?? "the instance couldn't be made");
                }
                return handle;
            }
            catch (Exception exception)
            {
                Native.Write(target.Host.Api, sink, exception.Message);
                return 0;
            }
        }

        /// <summary>Calls a script function by its engine name (Session.Call).</summary>
        /// <param name="session">The session.</param>
        /// <param name="instance">The instance.</param>
        /// <param name="function">The function's name (UTF-8), e.g. "onUpdate".</param>
        /// <param name="functionLength">Its bytes.</param>
        /// <param name="arguments">The encoded arguments.</param>
        /// <param name="argumentsLength">Their bytes.</param>
        /// <param name="wantsResult">1 to get what it returned.</param>
        /// <param name="sink">Receives the encoded result (if wanted), or the error.</param>
        /// <returns>1 when it ran, 2 when there's no such function, 0 after an error.</returns>
        [UnmanagedCallersOnly]
        public static int Call(IntPtr session, uint instance, byte* function, int functionLength, byte* arguments,
                               int argumentsLength, int wantsResult, IntPtr sink)
        {
            var target = Target<Session>(session);
            try
            {
                var values = new List<object?>();
                var reader = new ValueReader(new ReadOnlySpan<byte>(arguments, argumentsLength));
                while (!reader.AtEnd)
                {
                    values.Add(reader.Value());
                }
                string name = Text(function, functionLength);
                string? error = target.Call(instance, name, values.ToArray(), out object? result, out bool found);
                if (error == null && !found)
                {
                    return 2;
                }
                if (error == null && wantsResult == 0)
                {
                    return 1;
                }
                if (error == null)
                {
                    var writer = new ValueWriter();
                    try
                    {
                        writer.Value(result);
                        Native.Write(target.Host.Api, sink, writer.Written);
                        return 1;
                    }
                    catch (ScriptException exception)
                    {
                        error = $"what {ApiGenerator.Pascal(name)} returned: {exception.Message}";
                    }
                }
                Native.Write(target.Host.Api, sink, error);
            }
            catch (Exception exception)
            {
                Native.Write(target.Host.Api, sink, exception.Message);
            }
            return 0;
        }

        /// <summary>A loaded script's property default (Session.ModuleValue).</summary>
        /// <param name="session">The session.</param>
        /// <param name="high">The script's AssetId, high half.</param>
        /// <param name="low">Its low half.</param>
        /// <param name="name">The property's name (UTF-8).</param>
        /// <param name="nameLength">Its bytes.</param>
        /// <param name="sink">Receives the encoded value.</param>
        /// <returns>1 when the script has it, 0 otherwise.</returns>
        [UnmanagedCallersOnly]
        public static int ModuleValue(IntPtr session, ulong high, ulong low, byte* name, int nameLength, IntPtr sink)
        {
            var target = Target<Session>(session);
            try
            {
                if (!target.ModuleValue(Id(high, low), Text(name, nameLength), out object? value))
                {
                    return 0;
                }
                var writer = new ValueWriter();
                writer.Value(value);
                Native.Write(target.Host.Api, sink, writer.Written);
                return 1;
            }
            catch (Exception)
            {
                return 0;
            }
        }

        /// <summary>Sets an instance's property (Session.SetField).</summary>
        /// <param name="session">The session.</param>
        /// <param name="instance">The instance.</param>
        /// <param name="name">The property's name (UTF-8).</param>
        /// <param name="nameLength">Its bytes.</param>
        /// <param name="value">The encoded value.</param>
        /// <param name="valueLength">Its bytes.</param>
        [UnmanagedCallersOnly]
        public static void SetField(IntPtr session, uint instance, byte* name, int nameLength, byte* value,
                                    int valueLength)
        {
            try
            {
                var reader = new ValueReader(new ReadOnlySpan<byte>(value, valueLength));
                Target<Session>(session).SetField(instance, Text(name, nameLength), reader.Value());
            }
            catch (Exception)
            {
                // A value that doesn't fit is ignored, as Session.SetField does.
            }
        }

        /// <summary>Drops an instance.</summary>
        /// <param name="session">The session.</param>
        /// <param name="instance">The instance.</param>
        [UnmanagedCallersOnly]
        public static void Release(IntPtr session, uint instance)
        {
            try
            {
                Target<Session>(session).Release(instance);
            }
            catch (Exception)
            {
                // As DestroyHost.
            }
        }

        /// <summary>A script's properties without a scene (Host.Describe): a count, then name and value each.</summary>
        /// <param name="host">The host.</param>
        /// <param name="path">The script's path (UTF-8).</param>
        /// <param name="pathLength">Its bytes.</param>
        /// <param name="text">Its source (UTF-8).</param>
        /// <param name="textLength">Its bytes.</param>
        /// <param name="sink">Receives the encoded list, or the error.</param>
        /// <returns>1 with the list, 0 with the error.</returns>
        [UnmanagedCallersOnly]
        public static int Describe(IntPtr host, byte* path, int pathLength, byte* text, int textLength, IntPtr sink)
        {
            var target = Target<Host>(host);
            string scriptPath = Text(path, pathLength);
            try
            {
                List<(string Name, object? Value)>? properties =
                    target.Describe(scriptPath, Text(text, textLength), out string? error);
                if (properties == null)
                {
                    Native.Write(target.Api, sink, error ?? $"{scriptPath}: doesn't load");
                    return 0;
                }
                var writer = new ValueWriter();
                writer.UInt32((uint)properties.Count);
                foreach ((string name, object? value) in properties)
                {
                    writer.String(name);
                    writer.Value(value);
                }
                Native.Write(target.Api, sink, writer.Written);
                return 1;
            }
            catch (Exception exception)
            {
                Native.Write(target.Api, sink, Host.Describe(exception, scriptPath));
                return 0;
            }
        }

        /// <summary>Creates a host on an API assembly compiled before (Host.CreateFromImage): nothing is compiled, and
        ///     Roslyn isn't loaded.</summary>
        /// <param name="api">A NativeApi.</param>
        /// <param name="description">The encoded API table.</param>
        /// <param name="length">Its bytes.</param>
        /// <param name="image">The API assembly.</param>
        /// <param name="imageLength">Its bytes.</param>
        /// <param name="sink">Receives the error.</param>
        /// <returns>The host's handle, or 0.</returns>
        [UnmanagedCallersOnly]
        public static IntPtr CreateHostFromImage(IntPtr api, byte* description, int length, byte* image,
                                                 int imageLength, IntPtr sink)
        {
            NativeApi native = *(NativeApi*)api;
            try
            {
                Host? host = Host.CreateFromImage(native, new ReadOnlySpan<byte>(description, length),
                                                  new ReadOnlySpan<byte>(image, imageLength).ToArray(), out string? error);
                if (host == null)
                {
                    Native.Write(native, sink, error ?? "the host couldn't start");
                    return IntPtr.Zero;
                }
                return GCHandle.ToIntPtr(GCHandle.Alloc(host));
            }
            catch (Exception exception)
            {
                Native.Write(native, sink, exception.ToString());
                return IntPtr.Zero;
            }
        }

        /// <summary>Loads a compiled script (Session.LoadImage).</summary>
        /// <param name="session">The session.</param>
        /// <param name="high">The script's AssetId, high half.</param>
        /// <param name="low">Its low half.</param>
        /// <param name="path">Its path (UTF-8).</param>
        /// <param name="pathLength">The path's bytes.</param>
        /// <param name="image">Its assembly.</param>
        /// <param name="imageLength">The assembly's bytes.</param>
        /// <param name="sink">Receives the error.</param>
        /// <returns>1 when it loaded, 0 otherwise.</returns>
        [UnmanagedCallersOnly]
        public static int LoadImage(IntPtr session, ulong high, ulong low, byte* path, int pathLength, byte* image,
                                    int imageLength, IntPtr sink)
        {
            var target = Target<Session>(session);
            string scriptPath = Text(path, pathLength);
            try
            {
                string? error = target.LoadImage(Id(high, low), scriptPath,
                                                 new ReadOnlySpan<byte>(image, imageLength).ToArray());
                if (error == null)
                {
                    return 1;
                }
                Native.Write(target.Host.Api, sink, error);
            }
            catch (Exception exception)
            {
                Native.Write(target.Host.Api, sink, Host.Describe(exception, scriptPath));
            }
            return 0;
        }

        /// <summary>Compiles a script to an assembly without loading it, for a packed game (LoadImage loads it
        ///     there).</summary>
        /// <param name="host">The host.</param>
        /// <param name="high">The script's AssetId, high half.</param>
        /// <param name="low">Its low half.</param>
        /// <param name="path">Its path as the game will name it (UTF-8), kept for line numbers.</param>
        /// <param name="pathLength">The path's bytes.</param>
        /// <param name="text">Its source (UTF-8).</param>
        /// <param name="textLength">The source's bytes.</param>
        /// <param name="sink">Receives the assembly, or the errors.</param>
        /// <returns>1 with the assembly, 0 with the errors.</returns>
        [UnmanagedCallersOnly]
        public static int CompileScript(IntPtr host, ulong high, ulong low, byte* path, int pathLength, byte* text,
                                        int textLength, IntPtr sink)
        {
            var target = Target<Host>(host);
            string scriptPath = Text(path, pathLength);
            try
            {
                CompileResult compiled = target.Tools().Compile($"Meow2.Script.{Id(high, low):x32}", scriptPath,
                                                                Text(text, textLength));
                if (compiled.Image == null)
                {
                    Native.Write(target.Api, sink, compiled.Error ?? $"{scriptPath}: doesn't compile");
                    return 0;
                }
                Native.Write(target.Api, sink, compiled.Image);
                return 1;
            }
            catch (Exception exception)
            {
                Native.Write(target.Api, sink, $"{scriptPath}: {exception.Message}");
                return 0;
            }
        }

        /// <summary>The host's API assembly (what CreateHostFromImage takes).</summary>
        /// <param name="host">The host.</param>
        /// <param name="sink">Receives the assembly.</param>
        [UnmanagedCallersOnly]
        public static void ApiImage(IntPtr host, IntPtr sink)
        {
            try
            {
                var target = Target<Host>(host);
                Native.Write(target.Api, sink, target.ApiImage);
            }
            catch (Exception)
            {
                // As DestroyHost: nothing written.
            }
        }

        /// <summary>Whether Roslyn's assemblies are loaded in the process.</summary>
        /// <returns>1 if they are.</returns>
        [UnmanagedCallersOnly]
        public static int CompilerLoaded()
        {
            try
            {
                return Host.CompilerLoaded() ? 1 : 0;
            }
            catch (Exception)
            {
                return 0;
            }
        }

        /// <summary>How much managed memory is in use (the whole process's GC heap).</summary>
        /// <returns>Bytes.</returns>
        [UnmanagedCallersOnly]
        public static long UsedBytes() => GC.GetTotalMemory(false);
    }
}

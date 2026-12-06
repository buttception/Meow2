// The way back into the engine: the function pointers the native side gives the host, and the one call the generated
// API makes (Native.Call), which runs an API function in the session whose scripts are running.

using System;
using System.Runtime.InteropServices;

namespace Meow2.Scripting.Hosting
{
    /// <summary>The native functions the host calls; filled by DotNetHost.cpp (struct NativeApi there).</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal unsafe struct NativeApi
    {
        /// <summary>
        /// Calls API function <c>index</c> of scriptApi() in a runtime with encoded arguments. Returns 1 with the
        /// encoded result, or 0 with the error message (UTF-8), both in the runtime's buffer until the next call.
        /// </summary>
        public delegate* unmanaged<IntPtr, int, byte*, int, byte**, int*, int> CallApi;

        /// <summary>Appends bytes to a native sink (results and errors the native side asked for).</summary>
        public delegate* unmanaged<IntPtr, byte*, int, void> Write;
    }

    /// <summary>Calls into the engine for the generated API.</summary>
    internal static unsafe class Native
    {
        // GLOBAL: the session whose scripts are running on this thread. Scripts call the API without a context
        // (`Scene.Find("x")`), so the API finds it here; set around every call into scripts (Session.Enter) and null
        // otherwise, like ApiContext on the native side (techstack §18, per-thread state behind an API).
        [ThreadStatic]
        private static Session? t_current;

        /// <summary>Makes a session the current one until the returned scope ends.</summary>
        /// <param name="session">The session; null: none (the API then refuses).</param>
        /// <returns>Restores the previous one when disposed.</returns>
        public static Scope Enter(Session? session)
        {
            Session? previous = t_current;
            t_current = session;
            return new Scope(previous);
        }

        /// <summary>Restores the previous current session.</summary>
        public readonly struct Scope : IDisposable
        {
            private readonly Session? m_previous;

            public Scope(Session? previous)
            {
                m_previous = previous;
            }

            public void Dispose() => t_current = m_previous;
        }

        /// <summary>Calls an engine API function (the generated bindings do).</summary>
        /// <param name="index">Its index in scriptApi().</param>
        /// <param name="arguments">Its arguments (null for nil).</param>
        /// <returns>Its result: null, bool, long, double, string, double[], string[], Entity, Entity[] or Record.</returns>
        /// <exception cref="ScriptException">When it fails, or outside a running script.</exception>
        public static object? Call(int index, params object?[] arguments)
        {
            Session session = t_current ??
                              throw new ScriptException("the engine API can only be used while the scene's scripts run");
            ValueWriter writer = session.ArgumentWriter;
            writer.Clear();
            foreach (object? argument in arguments)
            {
                writer.Value(argument);
            }
            byte* result = null;
            int length = 0;
            int ok;
            fixed (byte* data = writer.Written)
            {
                ok = session.Host.Api.CallApi(session.Runtime, index, data, writer.Length, &result, &length);
            }
            var bytes = new ReadOnlySpan<byte>(result, length);
            if (ok == 0)
            {
                throw new ScriptException(System.Text.Encoding.UTF8.GetString(bytes));
            }
            var reader = new ValueReader(bytes);
            return reader.Value();
        }

        /// <summary>A result as a number (the engine may give a whole number).</summary>
        public static double AsNumber(object? value) => value switch
        {
            double d => d,
            long l => l,
            _ => 0.0,
        };

        /// <summary>A result as a whole number.</summary>
        public static long AsInt(object? value) => value switch
        {
            long l => l,
            double d => (long)d,
            _ => 0,
        };

        /// <summary>A result as an entity (None for nil).</summary>
        public static Entity AsEntity(object? value) => value is Entity entity ? entity : Entity.None;

        /// <summary>Writes bytes to a native sink.</summary>
        public static void Write(NativeApi api, IntPtr sink, ReadOnlySpan<byte> bytes)
        {
            if (sink == IntPtr.Zero)
            {
                return;
            }
            fixed (byte* data = bytes)
            {
                api.Write(sink, data, bytes.Length);
            }
        }

        /// <summary>Writes text (UTF-8) to a native sink.</summary>
        public static void Write(NativeApi api, IntPtr sink, string text) =>
            Write(api, sink, System.Text.Encoding.UTF8.GetBytes(text));
    }
}

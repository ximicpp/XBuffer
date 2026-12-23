using System;
using System.Diagnostics;
using System.Reflection;

namespace XBufferNet {
    // The checks of development builds. While Enabled is true:
    //   - every message and delta gets the full check, whatever its link, so a
    //     trusted sender does not raise the maximum capacity;
    //   - what is about to be sent gets it too: damage done through a Span
    //     that the buffer had outgrown is found here, not at the receiver;
    //   - an XBuffer or XDeltaBaseline that was never disposed is reported.
    // On in the Unity editor, in development players, and in .NET programs
    // whose own assembly is a debug build. Set it before the first buffer.
    public static class XChecks {
        public static bool Enabled { get; set; } = Default();

        // Where a leak is reported, on the finalizer thread.
#if UNITY_5_3_OR_NEWER
        public static Action<string> Report { get; set; } = UnityEngine.Debug.LogError;
#else
        public static Action<string> Report { get; set; } = Console.Error.WriteLine;
#endif

        static bool Default() {
#if UNITY_EDITOR || DEVELOPMENT_BUILD
            return true;
#elif UNITY_5_3_OR_NEWER
            return false;
#else
            var debuggable = Assembly.GetEntryAssembly()?.GetCustomAttribute<DebuggableAttribute>();
            return debuggable != null && debuggable.IsJITOptimizerDisabled;
#endif
        }
    }

    // Held by an owner of native memory. It frees nothing: views of the owner
    // may still be in use.
    internal sealed class XLeak {
        readonly string owner;
        XLeak(string owner) { this.owner = owner; }
        ~XLeak() => XChecks.Report?.Invoke("XBuffer: " + owner + " was never disposed; its native memory is lost");

        internal static XLeak Watch(Type owner) => XChecks.Enabled ? new XLeak(owner.ToString()) : null;
        internal static void Disposed(XLeak leak) {
            if (leak != null) GC.SuppressFinalize(leak);
        }
    }
}

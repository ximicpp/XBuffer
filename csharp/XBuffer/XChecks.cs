using System;
using System.Diagnostics;
using System.Reflection;

namespace XBufferNet {
    // The checks of development builds. While Enabled is true:
    //   - a view whose element was removed, or moved by its container, throws; else such a view reads and writes what lies there
    //     now, as a reference in C++ does;
    //   - what was written through a `ref` that had ended is found by the next call that ends all views, and ends the program;
    //   - a buffer that was never disposed is reported.
    // On in programs whose own assembly is a debug build. Set it before the first buffer: it counts when a buffer is made.
    public static class XChecks {
        public static bool Enabled { get; set; } = Default();

        // Where a leak is reported, on the finalizer thread.
        public static Action<string> Report { get; set; } = Console.Error.WriteLine;

        static bool Default() {
            var debuggable = Assembly.GetEntryAssembly()?.GetCustomAttribute<DebuggableAttribute>();
            return debuggable != null && debuggable.IsJITOptimizerDisabled;
        }
    }

    // Held by an owner of native memory. It frees nothing: views of the owner may still be in use.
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

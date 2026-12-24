using System.Runtime.InteropServices;

namespace XBufferNet {
    // The C interface of the native core (csharp/native/xbuffer_core.h says
    // what each function does).
    internal static unsafe class Native {
        const string Library = "xbuffer_core";
        const CallingConvention Call = CallingConvention.Winapi;  // XC_CALL

        // XC_INTERFACE of that file, and the release both sides come from.
        const uint Interface = 3, Version = 2 << 16 | 5 << 8 | 0;

        // Throws when the loaded library belongs to another version of this
        // package, such as one left beside the program.
        internal static XTypeRef Checked(XTypeRef root) {
            ulong core = xc_abi();
            if (core != ((ulong)Interface << 32 | Version))
                throw new XBufferException("XBuffer: the C# code is version " + Name(Version) + " (interface " + Interface +
                                           "), but the native library that is loaded is version " + Name((uint)core) +
                                           " (interface " + (core >> 32) + "); update both");
            return root;
        }
        static string Name(uint version) => (version >> 16) + "." + (version >> 8 & 0xFF) + "." + (version & 0xFF);

        [DllImport(Library, CallingConvention = Call)]
        static extern ulong xc_abi();

        [DllImport(Library, CallingConvention = Call)]
        internal static extern XCtl* xc_new(XType* root, ulong schemaHash, ulong rootTypeId, uint maximumCapacity);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_free(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_reset(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_load(XCtl* c, byte* wire, uint bytes, int full);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_prepare(XCtl* c, uint bytes, int full);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_commit(XCtl* c, uint bytes, int full);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_apply(XCtl* c, byte* delta, uint bytes, int full);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_changed(XCtl* c, uint first, uint stride, uint count, uint from, uint* end);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_clear_changes(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_verify(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_relayout(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_shrink(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_wire(XCtl* c, uint* bytes);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void* xc_base_new();
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_base_free(void* b);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_save_delta(XCtl* c, void* b, int digest, uint* bytes);

        // Those that return an offset return uint.MaxValue when they failed,
        // with the reason in XCtl.error.
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_follow(XCtl* c, uint offset, uint version);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_follow_run(XCtl* c, uint offset, uint version, uint* bytes);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_open(XCtl* c, XType* type, uint head, uint index);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_open_text(XCtl* c, XType* type, uint head, uint index, byte* key, uint length);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_remove(XCtl* c, XType* type, uint head, uint index);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_reserve(XCtl* c, XType* type, uint head, uint capacity);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_assign(XCtl* c, XType* type, uint head, void* source, uint count);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_clear(XCtl* c, XType* type, uint head);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_destroy(XCtl* c, XType* type, uint offset);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_set_text(XCtl* c, uint head, byte* text, uint length);
    }
}

using System;
using System.Runtime.InteropServices;

namespace XBufferNet {
    // The C interface of the native library. csharp/native/xbuffer_core.h says what each function does.
    internal static unsafe class Native {
        const string Library = "xbuffer_core";
        const CallingConvention Call = CallingConvention.Winapi;    // XC_CALL

        // XC_INTERFACE of that file, and the release both sides come from.
        const uint Interface = 66, Version = 3 << 16 | 0 << 8 | 0;

        // Throws when the loaded library belongs to another version of this package, such as one left beside the program.
        internal static void CheckVersion() {
            if (!BitConverter.IsLittleEndian)
                throw new PlatformNotSupportedException("XBuffer: C# needs a little-endian processor");
            ulong core = xc_abi();
            if (core != ((ulong)Interface << 32 | Version))
                throw new XBufferException("XBuffer: the C# code is version " + Name(Version) + " (interface " + Interface +
                                           "), but the native library that is loaded is version " + Name((uint)core) +
                                           " (interface " + (core >> 32) + "); update both");
        }
        static string Name(uint version) => (version >> 16) + "." + (version >> 8 & 0xFF) + "." + (version & 0xFF);

        [DllImport(Library, CallingConvention = Call)]
        static extern ulong xc_abi();
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void* xc_type(XDescription* description);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void* xc_message(byte* name, uint length, void* root, uint toPlayers, ulong* fingerprint);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_shape(void* map, XShape* shape);

        // A buffer.
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XCtl* xc_new(void* message, uint limit);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_free(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_attach(void* address, void* message);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_detach(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_start_checks(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_stop_checks(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_take_memory(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_at(XCtl* c, uint offset);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_look(XCtl* c, byte* place, uint bytes, uint number, uint* why);

        // The message as a whole.
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_borrow(XCtl* c, byte** start, uint* bytes);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_tidy(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_pack_into(XCtl* c, byte* to, uint* bytes);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_load(XCtl* c, byte* message, uint bytes, uint untrusted, uint limit);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_prepare(XCtl* incoming, XCtl* reuse, uint bytes, uint limit, byte** memory);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_commit(XCtl* incoming, XCtl* to, uint bytes, uint untrusted, uint limit);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_clear(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_reserve(XCtl* c, uint bytes);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_copy(XCtl* to, XCtl* from);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_set_limit(XCtl* c, uint limit);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_size(XCtl* c);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern uint xc_memory(XCtl* c);

        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_hello(void** messages, uint count, byte* to, uint* bytes);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_check_hello(void** messages, uint count, byte* hello, uint bytes, byte* different);

        // Transactions and deltas.
        internal const int Transaction = 1792;      // XC_TRANSACTION
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_begin_transaction(XCtl* c, void* sender, void* memory, XSaved* saved);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_end_transaction(void* memory, uint keep);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void* xc_new_sender();
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_free_sender(void* sender);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_next(void* sender, XCtl* c, XFrame* frame);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_whole(void* sender, XFrame* frame);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_restart(void* sender);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern XError xc_apply(XCtl* c, XStream* stream, byte* frame, uint bytes, uint limit, uint checks);

        // Content; `type` is that of the container whose handle is given.
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_push(XCtl* c, void* type, byte* handle, void* from);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_insert(XCtl* c, void* type, byte* handle, uint index, uint count, void* from);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_insert_text(XCtl* c, byte* handle, uint index, byte* text, uint length);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_assign(XCtl* c, void* type, byte* handle, void* from, uint count);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_erase(XCtl* c, void* type, byte* handle, uint index, uint count);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_erase_marked(XCtl* c, void* type, byte* handle, ulong* gone);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_resize(XCtl* c, void* type, byte* handle, uint count);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_find(XCtl* c, void* type, byte* handle, void* key, uint length, uint* index);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_insert_entry(XCtl* c, void* type, byte* handle, uint index, void* key, uint length);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_erase_entry(XCtl* c, void* type, byte* handle, uint index);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_reserve_elements(XCtl* c, void* type, byte* handle, uint count);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_clear_elements(XCtl* c, void* type, byte* handle);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_set_text(XCtl* c, byte* handle, byte* text, uint length);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_append_text(XCtl* c, byte* handle, byte* text, uint length);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern byte* xc_emplace(XCtl* c, void* type, byte* place);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_reset(XCtl* c, void* type, byte* place);
        [DllImport(Library, CallingConvention = Call)]
        internal static extern void xc_copy_value(XCtl* c, void* type, byte* to, XCtl* source, byte* from);
    }
}

# XBuffer for C# (experimental)

Reads and changes XBuffer messages in place from C#: .NET programs exchange the same bytes with C++ programs, with no
serialization step and no garbage.

```csharp
static readonly XReceiver FromServer = new XReceiver(XLink.Trusted, limit: 1 << 20);

using var buffer = new XBuffer<WorldView>();                    // keep it, use it for every message

if (FromServer.Load(buffer, bytes) != XError.Ok) return;        // nothing is decoded
foreach (Unit unit in buffer.Root.units) Show(unit);

buffer.Edit(world => {                                          // the only place where the content changes
    var unit = world.units.Add();
    unit.name.Set("Archer");
});
socket.Send(buffer.Borrow());                                   // the message as it lies there
```

`WorldView` and `Unit` are C++ types; the C++ library writes their C# code. The guide:
https://github.com/ximicpp/XBuffer/blob/main/docs/CSHARP.md

# XBuffer for C# (experimental)

Reads and changes XBuffer messages in place from C#: .NET programs exchange the same bytes with C++ programs, with no
serialization step and no garbage.

```csharp
static readonly XReceiver FromServer = new XReceiver(XLink.Trusted, limit: 1 << 20);

using var buffer = new XBuffer<WorldView>();                    // keep it, use it for every message

if (FromServer.Load(buffer, bytes) != XError.Ok) return;        // nothing is decoded
WorldView world = buffer.Root;
foreach (Unit unit in world.units) Show(unit);

world.units[3].hp -= 5;                                         // fields are references into the message
world.units.Add().name.Set("Archer");
socket.Send(buffer.Borrow());                                   // the message as it lies there
```

`WorldView` and `Unit` are C++ types; the C++ library writes their C# code. The guide:
https://github.com/ximicpp/XBuffer/blob/main/docs/CSHARP.md

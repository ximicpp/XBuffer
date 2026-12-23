# XBuffer for C# (experimental)

Reads and changes XBuffer messages in place from C#: .NET programs exchange the same bytes with C++
programs, with no serialization step and no garbage.

```csharp
using var buffer = new XBuffer<WorldView>(XLink.FromServer);   // keep it, use it for every message

if (buffer.Load(bytes) != XError.Ok) return;                   // checked; nothing is decoded
foreach (Unit unit in buffer.Root.units)
    if (unit.hp < 10) unit.hp += 5;                            // writes into the message
Unit mine = buffer.Root.units.Add();                           // a view: it follows its unit
mine.name.Set("Archer");
socket.Send(buffer.Wire);                                      // ready to send as it lies there
```

`WorldView` and `Unit` are C++ types; `xbuffer_csharp.hpp` of the C++ library writes their C# code.
How to do that, and the rest of the guide:
https://github.com/ximicpp/XBuffer/blob/main/docs/CSHARP.md

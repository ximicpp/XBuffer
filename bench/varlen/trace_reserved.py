"""Generate disposable counting headers for reserved.cpp. Never time these."""
from pathlib import Path
import shutil
import sys


def inject(text, signature, name):
    if text.count(signature) != 1:
        raise ValueError(f"expected a single {signature}")
    start = text.index("{", text.index(signature)) + 1
    return text[:start] + f"\n        ++::events.{name};" + text[start:]


def prepare(root, out):
    out.mkdir()
    for path in root.glob("xbuffer*.hpp"):
        shutil.copyfile(path, out / path.name)
    proxy = out / "xbuffer_proxy.hpp"
    text = proxy.read_text(encoding="utf8")
    for function, name in [
        ("Found refind(Anchor a,", "refinds"),
        ("Pushed push_other_of(", "fallbacks"),
        ("Grow push_hooked(", "hooked"),
        ("reserve_slow(proxy_detail::Anchor a,", "reserves"),
    ]:
        text = inject(text, function, name)
    proxy.write_bytes(text.encode("utf8"))


if __name__ == "__main__":
    source, destination = sys.argv[1:]
    prepare(Path(source), Path(destination))

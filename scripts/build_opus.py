"""按上游源码清单编译定点 libopus；不改变 Arduino 或其他库的编译选项。"""
import hashlib
from pathlib import Path
import tarfile
import urllib.request

Import("env")

name = "opus-1.5.2"
sha = "65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1"
cache = Path(env.subst("$PROJECT_DIR")) / ".pio"
root = cache / name
archive = cache / (name + ".tgz")
cache.mkdir(exist_ok=True)

if not (root / ".ready").exists():
    if not archive.exists() or hashlib.sha256(archive.read_bytes()).hexdigest() != sha:
        urllib.request.urlretrieve("https://downloads.xiph.org/releases/opus/" + name + ".tar.gz", archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != sha:
        raise RuntimeError("libopus SHA256 mismatch")
    with tarfile.open(archive) as package:
        package.extractall(cache)
    (root / ".ready").touch()

sources = []
for part in ("opus", "silk", "celt"):
    manifest = (root / (part + "_sources.mk")).read_text(encoding="utf8")
    for line in manifest.replace("\\\n", " ").splitlines():
        key, _, files = line.partition("=")
        if key.strip() in ("OPUS_SOURCES", "SILK_SOURCES", "SILK_SOURCES_FIXED", "CELT_SOURCES"):
            sources.extend("+<" + f + ">" for f in files.split() if f.endswith(".c"))

Import("projenv")
projenv.Append(CPPPATH=[str(root / "include")])
codec = env.Clone()
codec.Append(CPPPATH=[str(root / d) for d in ("include", "celt", "silk", "silk/fixed", "src")],
             CPPDEFINES=["OPUS_BUILD", "FIXED_POINT", "DISABLE_FLOAT_API", "VAR_ARRAYS"])
library = codec.BuildLibrary("$BUILD_DIR/libopus", str(root), src_filter=sources)
env.Prepend(LIBS=[library])

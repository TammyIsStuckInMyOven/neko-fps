"""Make a portable ZIP from the current Windows build."""

from importlib.metadata import distribution
from pathlib import Path
import sys
from urllib.request import urlopen
from zipfile import ZipFile, ZIP_DEFLATED


def add_notices(archive):
    archive.write(Path(sys.base_prefix) / "LICENSE.txt", "notices/Python.txt")
    for package in ("pillow", "pystray", "six", "pyinstaller", "cryptography", "cffi", "pycparser"):
        dist = distribution(package)
        for path in dist.files:
            if ".dist-info" in str(path) and path.name.startswith(("LICENSE", "COPYING")):
                archive.write(dist.locate_file(path), f"notices/{package}/{path.name}")
            elif package == "pystray" and path.parts[0] == "pystray" and path.suffix == ".py":
                archive.write(dist.locate_file(path), f"notices/source/{path.as_posix()}")

    for name in ("LICENSE.txt", "THIRD_PARTY.txt"):
        url = f"https://raw.githubusercontent.com/GameTechDev/PresentMon/v2.6.1/{name}"
        with urlopen(url, timeout=20) as response:
            archive.writestr(f"notices/PresentMon/{name}", response.read())


if __name__ == "__main__":
    output = Path("dist/Neko-FPS-Windows-x64.zip")
    temp = output.with_suffix(".tmp")
    with ZipFile(temp, "w", compression=ZIP_DEFLATED) as archive:
        archive.write("dist/Neko FPS.exe", "Neko FPS.exe")
        archive.write("Quick start.txt")
        add_notices(archive)
    temp.replace(output)
    print(output.resolve())

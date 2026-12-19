"""Verify signed release metadata before accepting the portable Windows build."""

import base64
from hashlib import sha256
from io import BytesIO
import json
import os
from pathlib import Path
import re
import tempfile
import time
from urllib.request import Request, urlopen
from zipfile import ZipFile

from cryptography import x509
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import padding


VERSION = "1.0.1"
ORIGIN = "https://abdulla.one/neko/"
ARCHIVE = "Neko-FPS-Windows-x64.zip"
LIMIT = 25 * 1024 * 1024


def fetch(name, limit):
    request = Request(ORIGIN + name, headers={"User-Agent": f"NekoFPS-Updater/{VERSION} (Windows x64)"})
    with urlopen(request, timeout=15) as response:
        data = response.read(limit + 1)
    if len(data) > limit:
        raise ValueError("Oversized download")
    return data


def check_for_update():
    release = json.loads(fetch("latest.json", 4096))
    version = release["version"]
    digest = release["sha256"]
    if not re.fullmatch(r"[0-9]{1,6}\.[0-9]{1,6}\.[0-9]{1,6}", version):
        raise ValueError("Invalid release version")
    if not re.fullmatch("[a-f0-9]{64}", digest):
        raise ValueError("Invalid checksum")
    certificate = Path(__file__).with_name("release-cert.pem").read_bytes()
    key = x509.load_pem_x509_certificate(certificate).public_key()
    key.verify(base64.b64decode(release["signature"], validate=True),
               f"NekoFPS|windows-x64|{version}|{digest}".encode("ascii"),
               padding.PKCS1v15(), hashes.SHA256())
    if tuple(map(int, version.split("."))) <= tuple(map(int, VERSION.split("."))):
        return None
    package = fetch(ARCHIVE, LIMIT)
    if sha256(package).hexdigest() != digest:
        raise ValueError("Release checksum mismatch")
    with ZipFile(BytesIO(package)) as archive:
        executable = archive.getinfo("Neko FPS.exe")
        if not 0 < executable.file_size <= LIMIT:
            raise ValueError("Invalid executable size")
        return version, archive.read(executable)


def install(target, executable):
    backup = target.with_suffix(".neko-previous")
    file = tempfile.NamedTemporaryFile(dir=target.parent, delete=False)
    staged = Path(file.name)
    try:
        with file:
            file.write(executable)
            file.flush()
            os.fsync(file.fileno())
        try:
            staged.replace(target)
        except PermissionError:
            # The bootloader briefly locks the executable, then permits rename.
            deadline = time.monotonic() + 3
            while True:
                try:
                    target.replace(backup)
                    break
                except PermissionError as error:
                    if error.winerror != 32 or time.monotonic() >= deadline:
                        raise
                    time.sleep(0.15)
            try:
                staged.rename(target)
            except OSError:
                backup.rename(target)
                raise
    finally:
        staged.unlink(missing_ok=True)

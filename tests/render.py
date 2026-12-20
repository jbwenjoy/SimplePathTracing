"""Small GPU integration test. No external Python packages are required."""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

exe = sys.argv[1]


def render(folder, name, *args):
    png = Path(folder) / (name + ".png")
    result = subprocess.run(
        [exe, "--width", "321", "--height", "181", "--samples", "64",
         "--output", str(png), *args], check=True, stdout=subprocess.PIPE, timeout=60)
    data = png.read_bytes()
    assert data.startswith(b"\x89PNG\r\n\x1a\n")
    assert struct.unpack(">II", data[16:24]) == (321, 181)
    mean = float(re.search(rb"mean=([0-9.]+)", result.stdout)[1])
    assert 0.12 < mean < 0.26, result.stdout
    return mean, data


with tempfile.TemporaryDirectory(dir=".") as folder:
    hdr, raw = render(folder, "raw", "--no-denoise")
    filtered_hdr, filtered = render(folder, "filtered")
    bsdf_hdr, bsdf = render(folder, "bsdf", "--no-direct", "--no-denoise")
    assert hdr == filtered_hdr and raw != filtered
    assert abs(hdr - bsdf_hdr) < 0.005 and raw != bsdf
    assert render(folder, "repeat", "--no-denoise")[1] == raw

for args in (["--samples", "0"], ["--width", "-1"], ["--depth"], ["--output", "x.png"]):
    assert subprocess.run([exe, *args], timeout=5).returncode != 0

"""Download and verify a specific benchtop-host binary SDK (Python 3.8+)."""
import argparse
import hashlib
import json
import re
from pathlib import Path
from urllib.parse import urlencode
from urllib.request import urlopen

BASE = "http://192.168.3.13:8081"
REPO = "raw-build-deps"
PACKAGES = {
    "armlinux": ("aarch64", "tar.gz"),
    "x86linux": ("x86_64", "tar.gz"),
    "windows": ("x64-mingw13", "zip"),
}


def assets():
    query = {"repository": REPO, "q": "benchtop-host"}
    while True:
        with urlopen(BASE + "/service/rest/v1/search/assets?" + urlencode(query), timeout=15) as r:
            page = json.load(r)
        yield from page["items"]
        if not page.get("continuationToken"):
            break
        query["continuationToken"] = page["continuationToken"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=PACKAGES)
    parser.add_argument("qt", help="Qt directory suffix, e.g. 5.12 or 6.5.3")
    parser.add_argument("--version", default="2.0.0", help="Exact SDK version (default: 2.0.0)")
    args = parser.parse_args()
    if not re.fullmatch(r"\d+\.\d+(?:\.\d+)?", args.qt):
        parser.error("Expected a numeric Qt version")
    arch, ext = PACKAGES[args.platform]
    label = f"{args.platform}-{arch}-qt{args.qt}.{ext}"
    if not re.fullmatch(r"\d+\.\d+\.\d+", args.version):
        parser.error("Expected a release version such as 2.0.0")
    expected = (f"benchtop-host/{args.version}/{args.platform}/qt{args.qt}/"
                f"benchtop-host-{args.version}-{label}")
    item = next((item for item in assets() if item["path"].lstrip("/") == expected), None)
    if not item:
        parser.error(f"SDK not found: {expected}. Build from source or check the published versions.")
    path = item["path"].lstrip("/")
    digest = item["checksum"]["sha256"]
    with urlopen(f"{BASE}/repository/{REPO}/{path}", timeout=30) as response:
        data = response.read()
    if hashlib.sha256(data).hexdigest() != digest:
        raise SystemExit("SHA256 mismatch: " + path)
    target = Path(path).name
    Path(target).write_bytes(data)
    print(target)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError) as error:
        raise SystemExit(f"Cannot fetch SDK: {error}")

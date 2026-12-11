#!/usr/bin/env python3
"""Write a payload manager catalog for a release ELF and its Git tag."""
import datetime
import hashlib
import json
import re
import sys
from pathlib import Path

tag, filename = sys.argv[1:]
if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag):
    raise SystemExit("expected a release tag such as v1.5.0")
payload = Path(filename)
repo = "https://github.com/JohninNLD/debrid-manager-ps5"
catalog = {
    "name": "Debrid Manager",
    "payloads": [{
        "id": "debrid-manager",
        "name": "Debrid Manager",
        "filename": "debrid-manager.elf",
        "url": f"{repo}/releases/download/{tag}/debrid-manager.elf",
        "version": tag[1:],
        "last_update": datetime.date.today().isoformat(),
        "checksum": hashlib.sha256(payload.read_bytes()).hexdigest(),
        "description": "Browse and download files from TorBox, Real-Debrid and Premiumize on PS5.",
        "category": "Tools",
        "author": "JohninNL",
        "source": repo,
    }],
}
print(json.dumps(catalog, indent=2))

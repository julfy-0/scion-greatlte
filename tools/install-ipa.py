#!/usr/bin/env python3
"""Sideload an .ipa onto the Note8 over log_http (POST /put + GET /reg_app)."""
import sys
import urllib.parse
import urllib.request
import zipfile


def main():
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <app.ipa> [http://192.168.0.103:8080]")
        sys.exit(2)
    ipa = sys.argv[1]
    base_url = (sys.argv[2] if len(sys.argv) > 2 else "http://192.168.0.103:8080").rstrip("/")

    with zipfile.ZipFile(ipa, "r") as z:
        app_dirs = sorted({
            parts[1]
            for name in z.namelist()
            for parts in [name.split("/")]
            if len(parts) >= 3 and parts[0] == "Payload" and parts[1].endswith(".app")
        })
        if not app_dirs:
            raise SystemExit("No Payload/*.app found in .ipa")
        app_name = app_dirs[0]
        prefix = f"Payload/{app_name}/"
        dest_root = f"/private/var/Applications/{app_name}"
        files = [zi for zi in z.infolist() if zi.filename.startswith(prefix) and not zi.is_dir()]
        print(f"Installing {app_name} ({len(files)} files) -> {dest_root}")
        for zi in files:
            rel = zi.filename[len(prefix):]
            dest = f"{dest_root}/{rel}"
            data = z.read(zi.filename)
            url = f"{base_url}/put?path={urllib.parse.quote(dest, safe='/')}"
            req = urllib.request.Request(url, data=data, method="POST")
            req.add_header("Content-Length", str(len(data)))
            with urllib.request.urlopen(req, timeout=30) as r:
                if r.status != 200:
                    raise SystemExit(f"PUT {dest} failed: {r.status}")

        reg_url = f"{base_url}/reg_app?path={urllib.parse.quote(dest_root, safe='/')}"
        with urllib.request.urlopen(reg_url, timeout=15) as r:
            print(r.read().decode("utf-8", "replace").strip())


if __name__ == "__main__":
    main()

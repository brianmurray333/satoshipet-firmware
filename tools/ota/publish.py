#!/usr/bin/env python3
"""Sign a SatoshiPet firmware build and publish it to Ganamos.

Run on your own computer (the signing key lives there, nowhere else):

    python3 tools/ota/publish.py path/to/satoshi_pet_heltec.ino.bin

It reads the version from satoshi_pet_heltec/version.h (or, when run on its
own outside the repo, from the firmware file itself), signs
"satoshipet-fw|<version>|<code>|<size>|<sha256>" with
~/.satoshipet/satoshipet-ota-private.pem (openssl), and uploads the file and
signature. Pets download it while they sleep, check the signature, and
install it when idle.

Options:
    --key PATH        signing key (default ~/.satoshipet/satoshipet-ota-private.pem)
    --rollout N       percent of pets to offer it to first (default 100)
    --server URL      default https://www.ganamos.earth
    --dry-run         sign and check, don't upload

The upload needs FIRMWARE_PUBLISH_TOKEN in your environment (the same value
as in Vercel). That token can only store a release; only your key can make
one a pet will install.
"""
import argparse, base64, hashlib, os, re, subprocess, sys, tempfile, urllib.request, urllib.error

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def version_code(version):
    major, minor, patch = (int(x) for x in version.split("."))
    return major * 10000 + minor * 100 + patch


def read_version():
    """version.h's version, or None when this script isn't inside the repo"""
    path = os.path.join(ROOT, "satoshi_pet_heltec", "version.h")
    if not os.path.exists(path):
        return None
    text = open(path).read()
    version = re.search(r'#define FIRMWARE_VERSION "(\d{1,2}\.\d{1,2}\.\d{1,2})"', text).group(1)
    code = int(re.search(r"#define FIRMWARE_VERSION_CODE (\d+)", text).group(1))
    major, minor, patch = (int(x) for x in version.split("."))
    if code != major * 10000 + minor * 100 + patch:
        sys.exit(f"version.h: FIRMWARE_VERSION_CODE {code} doesn't match {version} "
                 f"(should be {major * 10000 + minor * 100 + patch})")
    return version, code


def main():
    ap = argparse.ArgumentParser(description="Sign and publish a SatoshiPet firmware release")
    ap.add_argument("bin")
    ap.add_argument("--key", default=os.path.expanduser("~/.satoshipet/satoshipet-ota-private.pem"))
    ap.add_argument("--rollout", type=int, default=100)
    ap.add_argument("--server", default="https://www.ganamos.earth")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    data = open(args.bin, "rb").read()
    if not data or data[0] != 0xE9:
        sys.exit(f"{args.bin} isn't an ESP32 firmware image (use the .ino.bin, not the merged one)")
    if version_in_bin := re.search(rb"Satoshi Pet boot, firmware (\d+\.\d+\.\d+)", data):
        built = version_in_bin.group(1).decode()
    else:
        built = None
    from_header = read_version()
    if from_header is None:
        # Run on its own: the firmware file says which version it is
        if not built or not re.fullmatch(r"\d{1,2}\.\d{1,2}\.\d{1,2}", built):
            sys.exit("Can't tell this file's version: run publish.py from the firmware repo")
        version, code = built, version_code(built)
    else:
        version, code = from_header
    if built and built != version:
        sys.exit(f"The file was built as {built} but version.h says {version}: rebuild, or fix version.h")
    if not 1 <= args.rollout <= 100:
        sys.exit("--rollout must be 1-100")

    sha = hashlib.sha256(data).hexdigest()
    manifest = f"satoshipet-fw|{version}|{code}|{len(data)}|{sha}"
    with tempfile.NamedTemporaryFile() as m, tempfile.NamedTemporaryFile() as sig:
        m.write(manifest.encode())
        m.flush()
        subprocess.run(["openssl", "dgst", "-sha256", "-sign", args.key, "-out", sig.name, m.name], check=True)
        signature = base64.b64encode(open(sig.name, "rb").read()).decode()
        # Check it with the public half before anything leaves this computer
        pub = subprocess.run(["openssl", "ec", "-in", args.key, "-pubout"], check=True, capture_output=True).stdout
        with tempfile.NamedTemporaryFile() as p:
            p.write(pub)
            p.flush()
            subprocess.run(["openssl", "dgst", "-sha256", "-verify", p.name, "-signature", sig.name, m.name],
                           check=True, capture_output=True)

    print(f"Version {version} (code {code}), {len(data)} bytes, sha256 {sha}")
    print("Signed and checked.")
    if args.dry_run:
        return

    token = os.environ.get("FIRMWARE_PUBLISH_TOKEN")
    if not token:
        sys.exit("Set FIRMWARE_PUBLISH_TOKEN (the same value as in Vercel) to upload")
    req = urllib.request.Request(
        args.server.rstrip("/") + "/api/admin/firmware",
        data=data,
        method="POST",
        headers={
            "Authorization": f"Bearer {token}",
            "Content-Type": "application/octet-stream",
            "X-Firmware-Version": version,
            "X-Firmware-Signature": signature,
            "X-Rollout-Percent": str(args.rollout),
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            print("Published:", r.read().decode())
    except urllib.error.HTTPError as e:
        sys.exit(f"Upload refused ({e.code}): {e.read().decode()}")


if __name__ == "__main__":
    main()

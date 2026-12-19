#!/usr/bin/env bash
# Makes the release signing key for over-the-air updates. Run ONCE, on your
# own computer. Needs openssl.
#
#   satoshipet-ota-private.pem  SECRET. Signs releases. Never commit it, never
#                               put it on a server; back it up offline (a
#                               password manager or an encrypted USB stick).
#                               Lose it and pets already out there can only
#                               get a new key over USB.
#   satoshipet-ota-public.pem   Public. Goes into the firmware
#                               (satoshi_pet_heltec/ota_pubkey.h) and into
#                               Vercel as FIRMWARE_PUBLIC_KEY_PEM.
set -euo pipefail
dir="${1:-$HOME/.satoshipet}"
mkdir -p "$dir"
chmod 700 "$dir"
priv="$dir/satoshipet-ota-private.pem"
pub="$dir/satoshipet-ota-public.pem"
if [ -e "$priv" ]; then
  echo "A key already exists at $priv - not replacing it." >&2
  exit 1
fi
openssl ecparam -name prime256v1 -genkey -noout -out "$priv"
chmod 600 "$priv"
openssl ec -in "$priv" -pubout -out "$pub" 2>/dev/null
echo "Private key (keep secret, back it up): $priv"
echo "Public key: $pub"
echo
echo "For satoshi_pet_heltec/ota_pubkey.h:"
echo "static const char OTA_PUBLIC_KEY_PEM[] ="
sed 's/.*/  "&\\n"/' "$pub"
echo "  ;"

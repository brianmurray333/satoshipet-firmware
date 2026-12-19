# Over-the-air updates

Pets update themselves from Ganamos, but only with a release signed by the
key on your computer. The server never has that key.

## Once

1. Make the key: `tools/ota/keygen.sh` (writes `~/.satoshipet/`). Back up
   `satoshipet-ota-private.pem` somewhere offline.
2. Put the printed public key into `satoshi_pet_heltec/ota_pubkey.h`, and
   into Vercel as `FIRMWARE_PUBLIC_KEY_PEM` (the whole PEM, with its lines).
3. In Vercel, set `FIRMWARE_PUBLISH_TOKEN` to a long random string
   (`openssl rand -hex 32`) and keep the same value in your shell.
4. Flash every pet over USB once with a build that has the public key. From
   then on they update themselves.

## Each release

1. Raise `FIRMWARE_VERSION` / `FIRMWARE_VERSION_CODE` in
   `satoshi_pet_heltec/version.h` (0.2.0 -> 200, 0.2.1 -> 201).
2. Build it (Arduino IDE: Sketch > Export Compiled Binary, or download the
   `firmware` artifact of the CI run for that commit).
3. `FIRMWARE_PUBLISH_TOKEN=... python3 tools/ota/publish.py satoshi_pet_heltec.ino.bin`
   (add `--rollout 20` to offer it to a fifth of the pets first).

## On the pet

- It hears about the release at its next server check.
- It downloads while asleep (display off, battery at 40%+ or charging),
  checks the checksum and your signature, and throws away anything that
  doesn't match.
- It installs after 4 minutes with nobody pressing anything, never in quiet
  hours, restarts and shows "Updated! Firmware 0.2.0".
- If the new version restarts 3 times, or can't reach the server for 30
  minutes, before its first successful sync, the pet goes back to the old one
  and won't take that version again.

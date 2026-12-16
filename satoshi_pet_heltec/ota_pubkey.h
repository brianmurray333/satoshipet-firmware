#ifndef OTA_PUBKEY_H
#define OTA_PUBKEY_H

// The public half of the release signing key (ECDSA P-256), made on the
// owner's computer with tools/ota/keygen.sh. A pet installs an update only if
// it was signed with the matching private key, which never leaves that
// computer. Empty: this build never installs over-the-air updates.
//
// Paste the contents of satoshipet-ota-public.pem between the quotes, one
// "...\n" line per line of the file.
static const char OTA_PUBLIC_KEY_PEM[] = "";

#endif

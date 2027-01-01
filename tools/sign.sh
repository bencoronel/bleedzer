#!/bin/bash
# Signs the packages that the program takes as its next version (app/update.blood). Needs OpenSSL 3.
#   tools/sign.sh --new-key   once, by the owner: makes the key, keeps the private one out of the repository and writes the public one in the source
#   tools/sign.sh FILE...     leaves FILE.sig beside each, once it is good for the public key in the source. It signs with the
#                             private key in $BLEEDZER_SIGNING_KEY, or else with the file that --new-key made
set -euo pipefail
source=$(dirname "$0")/../app/update.blood
key=${XDG_CONFIG_HOME:-$HOME/.config}/bleedzer-release/ed25519.pem
die() { echo "$*" >&2; exit 1; }
# The last 32 bytes of its DER are the key itself.
public_of() { openssl pkey -in "$1" -pubout -outform DER | tail -c 32 | od -An -v -tx1 | tr -d ' \n'; }

grep -q '^priv const SIGNED_BY: str = "[0-9a-f]*"$' "$source" || die "$source has no SIGNED_BY"
signed_by=$(sed -n 's/^priv const SIGNED_BY: str = "\(.*\)"$/\1/p' "$source")

if [ "${1:-}" = --new-key ]; then
    [ ! -e "$key" ] || die "there is a key already, and it stays: $key
its public key, for SIGNED_BY in app/update.blood: $(public_of "$key")"
    # With another key, no program already installed would take the next version.
    [ -z "$signed_by" ] || die "app/update.blood has a public key already, and its private one is not in $key"
    made=$(openssl genpkey -algorithm ed25519)
    (umask 077; mkdir -p "$(dirname "$key")"; set -C; printf '%s\n' "$made" > "$key")
    sed -i "s/^priv const SIGNED_BY: str = \"\"$/priv const SIGNED_BY: str = \"$(public_of "$key")\"/" "$source"
    echo "the private key is in $key: keep a copy somewhere safe, as without it no installed program can be updated"
    echo "the public one is in app/update.blood: commit it"
    echo "for the workflow to sign, run:"
    echo "  gh secret set BLEEDZER_SIGNING_KEY --repo bencoronel/bleedzer < $(printf %q "$key")"
    exit
fi

[ $# -gt 0 ] || die "usage: tools/sign.sh --new-key | FILE..."
[ ${#signed_by} = 64 ] || die "app/update.blood has no public key: run tools/sign.sh --new-key"
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
if [ -n "${BLEEDZER_SIGNING_KEY:-}" ]; then key=$tmp/key; (umask 077; printf '%s\n' "$BLEEDZER_SIGNING_KEY" > "$key"); fi
[ -f "$key" ] || die "no private key: neither BLEEDZER_SIGNING_KEY nor $key"
# A DER header makes the 32 bytes a public key that openssl reads.
printf "$(sed 's/../\\x&/g' <<< "302a300506032b6570032100$signed_by")" > "$tmp/public"
for f; do
    openssl pkeyutl -sign -rawin -inkey "$key" -in "$f" -out "$tmp/sig"
    openssl pkeyutl -verify -rawin -pubin -keyform DER -inkey "$tmp/public" -in "$f" -sigfile "$tmp/sig" > /dev/null || die "$f: the private key is not that of app/update.blood"
    cp "$tmp/sig" "$f.sig"
    echo "signed: $f.sig"
done

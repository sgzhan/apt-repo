#!/usr/bin/env bash
set -euo pipefail

# Generate a dedicated RSA-4096 GPG key pair for signing your APT repository.
# Usage: ./scripts/generate-gpg-key.sh "My APT Repo" "apt@example.com"

NAME="${1:-GitHub APT Repository}"
EMAIL="${2:-apt@example.com}"

echo "==> Generating RSA-4096 GPG key for: ${NAME} <${EMAIL}>"
echo "    (No passphrase is set so GitHub Actions can sign non-interactively;"
echo "     if you prefer a passphrase, remove '%no-protection' and also set GPG_PASSPHRASE in GitHub Secrets.)"

TMP_HOME="$(mktemp -d)"
chmod 700 "${TMP_HOME}"
export GNUPGHOME="${TMP_HOME}"

gpg --batch --gen-key <<EOF
%echo Generating APT signing key...
Key-Type: RSA
Key-Length: 4096
Subkey-Type: RSA
Subkey-Length: 4096
Name-Real: ${NAME}
Name-Email: ${EMAIL}
Expire-Date: 0
%no-protection
%commit
%echo Done
EOF

KEY_ID="$(gpg --list-secret-keys --with-colons | awk -F: '/^sec/{print $5; exit}')"

gpg --armor --export-secret-keys "${KEY_ID}" > apt-private.key
gpg --armor --export "${KEY_ID}" > apt-public.asc
chmod 600 apt-private.key

rm -rf "${TMP_HOME}"

echo ""
echo "==> Done! Key ID: ${KEY_ID}"
echo "  - Private key saved to: apt-private.key  (DO NOT commit to git! Copy its full content into GitHub Secret: GPG_PRIVATE_KEY)"
echo "  - Public key saved to:  apt-public.asc   (Optional reference; GitHub Actions will auto-export gpg.asc to GitHub Pages)"

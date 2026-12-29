#!/bin/bash
# Standalone read-only client smoke test. All APT, GPG and package state is
# temporary. Run as an ordinary user, without apt-get install or sudo.
set -euo pipefail
[[ $EUID != 0 && $# == 0 ]] || { echo "Run without sudo or arguments" >&2; exit 2; }
umask 077
export PATH=/usr/bin:/bin LC_ALL=C.UTF-8
base=$(dirname "$(realpath "$0")")
src=$(realpath "$base/../packages/l540x-wayland")
suite=https://sgzhan.github.io/apt-repo
fingerprint=B00FC4A836EBAEF5A9D16C9DCE37BF056027BC01
read -r expected filename <"$base/l540x-wayland.sha256"
[[ $filename =~ ^pool/l540x-wayland-session_([0-9]+\.[0-9]+\.[0-9]+)_arm64\.deb$ ]]
version=${BASH_REMATCH[1]}
name=l540x-wayland-session
temp=$(mktemp -d /tmp/l540-client.XXXXXXXX)
trap '[[ "$temp" == /tmp/l540-client.???????? && ! -L "$temp" ]] && rm -rf -- "$temp"' EXIT
cd "$temp"
export GNUPGHOME=$PWD/keys
mkdir keys empty
mkdir -p lists/partial cache/archives/partial
touch status
curl -q --proto '=https' --fail --silent --show-error --max-time 30 "$suite/gpg.asc" -o repo.asc
actual=$(gpg --batch --with-colons --show-keys repo.asc |awk -F: '$1=="pub"{k=1} $1=="fpr"&&k{print $10;k=0}')
[[ "$actual" == "$fingerprint" ]] || { echo "Unexpected repository key" >&2; exit 3; }
gpg --batch --dearmor -o repo.gpg repo.asc
sed "s|^Signed-By: .*$|Signed-By: $PWD/repo.gpg|" "$src/session/l540x-wayland.sources.example" >test.sources
[[ $(grep '^URIs:' test.sources) == "URIs: $suite" ]]
cp "$src/session/l540x-wayland.pref.example" prefs
cat >apt.conf <<EOF
Dir::Etc::main "/dev/null";
Dir::Etc::parts "$PWD/empty";
Dir::Etc::sourcelist "$PWD/test.sources";
Dir::Etc::sourceparts "$PWD/empty";
Dir::Etc::netrc "/dev/null";
Dir::Etc::netrcparts "$PWD/empty";
Dir::Etc::preferences "$PWD/prefs";
Dir::Etc::preferencesparts "$PWD/empty";
Dir::State "$PWD";
Dir::State::status "$PWD/status";
Dir::State::Lists "$PWD/lists";
Dir::Cache "$PWD/cache";
Dir::Log "$PWD";
Acquire::Languages "none";
Acquire::https::AllowRedirect "false";
Acquire::https::Timeout "35";
Acquire::Retries "1";
APT::Architecture "arm64";
APT::Architectures { "arm64"; };
EOF
export APT_CONFIG=$PWD/apt.conf
apt-get -o APT::Update::Error-Mode=any update
apt-cache policy "$name" >policy
cat policy
grep -Fxq "  Candidate: $version" policy || { echo "No matching signed package yet" >&2; exit 4; }
for other in keyd kitty linux-3-finger-drag;do
    apt-cache policy "$other" >other
    grep -Fq 'Candidate: (none)' other
    grep -Eq ' -1$' other
done
apt-get download "$name:arm64=$version"
echo "$expected  ${filename##*/}"|sha256sum -c
cmp "${filename##*/}" "$src/$filename"
python3 -IB "$src/session/inspect-deb.py" "$PWD/${filename##*/}"
echo "Signed ARM64 repository, package priority and binary match verified."

#!/bin/sh
# Download the DJGPP cross-compiler and the CWSDPMI stub into dos/toolchain.
set -e
cd "$(dirname "$0")"
case "$(uname -s)-$(uname -m)" in
    Darwin-*)     host=osx ;;       # x86-64 binaries: Apple silicon needs Rosetta
    Linux-x86_64) host=linux64 ;;
    Linux-i?86)   host=linux32 ;;
    *) echo "No prebuilt DJGPP for this host: see github.com/andrewwutw/build-djgpp" >&2; exit 1 ;;
esac
mkdir -p toolchain/csdpmi
cd toolchain
curl -fL -o djgpp.tar.bz2 "https://github.com/andrewwutw/build-djgpp/releases/download/v3.4/djgpp-$host-gcc1220.tar.bz2"
tar xjf djgpp.tar.bz2
rm djgpp.tar.bz2
curl -fL -o csdpmi/csdpmi7b.zip https://www.delorie.com/pub/djgpp/current/v2misc/csdpmi7b.zip
unzip -oq csdpmi/csdpmi7b.zip -d csdpmi
cp csdpmi/bin/CWSDSTUB.EXE .
echo "Toolchain ready. Now run: make"

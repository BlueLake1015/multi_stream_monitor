#!/usr/bin/env bash
# Builds FFmpeg for Windows with Direct3D 11 and DXVA2, so that GPUs of all makers can decode. Runs on Linux with MinGW-w64.
#
#   scripts/build_ffmpeg_windows.sh THIRD_PARTY [JOBS]
#
# THIRD_PARTY is the folder of the same name in msp_project after its scripts/build_deps_windows.sh: the libraries that
# FFmpeg needs and its sources come from there. Nothing is changed in it. The result is deps/ffmpeg-windows, which
# belongs in deps\ffmpeg on the Windows PC. It has the same version and interface as the original.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
from=$(cd "${1:?folder third_party of msp_project}" && pwd) jobs=${2:-$(($(nproc) / 2))}
build=$root/build-ffmpeg-windows stage=$root/build-ffmpeg-windows/stage out=$root/deps/ffmpeg-windows host=x86_64-w64-mingw32
source=$(ls -d "$from"/src/ffmpeg-* | sort -V | tail -1)
dlltool=$(command -v llvm-dlltool || ls /usr/lib/llvm-*/bin/llvm-dlltool | tail -1)

# A copy of the other libraries, without the FFmpeg that is in there
rm -rf "$build" && mkdir -p "$stage"
cp -a "$from/build-windows/stage/." "$stage/"
rm -rf "$stage"/include/{libav,libsw}* "$stage"/lib/{libav,libsw}* "$stage"/lib/{av,sw}*.def "$stage"/lib/pkgconfig/{libav,libsw}* "$stage"/bin/{av,sw,ff}*
old=$(sed -n 's/^prefix=//p' "$stage/lib/pkgconfig/libcrypto.pc")
sed -i "s|$old|$stage|g" "$stage"/lib/pkgconfig/*.pc

cd "$build"
export PKG_CONFIG_LIBDIR=$stage/lib/pkgconfig PKG_CONFIG_PATH=
cc=$(command -v $host-gcc-posix)
echo "configuring $(basename "$source")"
"$source/configure" --enable-cross-compile --cross-prefix=$host- --target-os=mingw32 --arch=x86_64 --cc="$cc" --cxx="$(command -v $host-g++-posix)" \
  --pkg-config=pkg-config --prefix="$stage" --enable-shared --disable-static --disable-doc --disable-autodetect --enable-w32threads \
  --enable-d3d11va --enable-dxva2 --enable-ffnvcodec --enable-nvenc --enable-nvdec --enable-cuvid \
  --enable-zlib --enable-libxml2 --enable-openssl --enable-gpl --enable-version3 \
  --enable-libx264 --enable-libx265 --enable-libsvtav1 --enable-libdav1d --enable-libsrt \
  --extra-cflags="-I$stage/include" --extra-ldflags="-L$stage/lib -static-libgcc" --extra-libs="$("$cc" -print-file-name=libwinpthread.a)" >configure.log 2>&1 ||
  { tail -20 configure.log; exit 1; }
make -j"$jobs" >make.log 2>&1 || { tail -30 make.log; exit 1; }
make install >install.log 2>&1

# The rest of the package is the original one
rm -rf "$out" && mkdir -p "$out" && cp -a "$from/prebuilt/windows-x64/." "$out/"
rm -rf "$out"/include/{libav,libsw}*
cp -a "$stage"/include/{libav,libsw}* "$out/include/"
for dll in "$stage"/bin/{av,sw}*-*.dll; do
  name=$(basename "$dll" .dll) library=${name%-*}
  [ -f "$out/bin/$name.dll" ] || { echo "$name.dll is not in the original package, so the version is another one"; exit 1; }
  cp "$dll" "$out/bin/"
  cp "$stage/lib/lib$library.dll.a" "$out/lib/"
  { echo "LIBRARY $name.dll"; echo EXPORTS; $host-objdump -p "$dll" | awk '/\[Ordinal\/Name Pointer\] Table/{t=1;next} t&&/^\s*\[/{print "    "$NF} t&&/^$/{t=0}'; } >"$out/lib/msvc/$library.def"
  "$dlltool" -m i386:x86-64 -d "$out/lib/msvc/$library.def" -l "$out/lib/msvc/$library.lib" -D "$name.dll"
done
cp "$stage"/bin/ff{mpeg,probe}.exe "$out/bin/"
echo "FFmpeg with Direct3D 11 and DXVA2, built by scripts/build_ffmpeg_windows.sh of Multi Stream Monitor. The rest is the original package:" | cat - "$from/prebuilt/windows-x64/BUILDINFO.txt" >"$out/BUILDINFO.txt"
du -sh "$out"

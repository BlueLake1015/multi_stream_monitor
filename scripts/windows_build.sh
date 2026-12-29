#!/usr/bin/env bash
# Copies the sources to a Windows PC over SSH and builds there with both versions of Visual Studio at the same time.
#
#   MSM_WINDOWS="-i KEY USER@HOST" scripts/windows_build.sh [Release|Debug] [test] [package]
#
# test:     runs the tests there, which needs Python in the PATH
# package:  makes dist/MultiStreamMonitor-VERSION-win64.zip of the build of Visual Studio 2022
# The PC needs Qt and FFmpeg where vs/Msm.props expects them.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
configuration=${1:-Release} test='' package=''
for word in "${@:2}"; do printf -v "$word" %s "$word"; done
target='C:\MultiStreamMonitor-src'
read -ra ssh <<<"${MSM_WINDOWS:?set MSM_WINDOWS to the arguments for ssh}"
remote() { ssh -o BatchMode=yes "${ssh[@]}" "$@"; }

# Everything is replaced except the libraries and the results
tar -C "$root" -czf - --exclude='./build*' --exclude=./out --exclude=./deps --exclude=./dist --exclude=./.git --exclude=__pycache__ . |
  remote "(if not exist $target mkdir $target) & cd /d $target & (for %d in (app core tests tools vs scripts third_party) do @if exist %d rmdir /s /q %d) & tar -xzf -"

build() { # version of Visual Studio, directory name of it, lane of ports
  local log="$root/build-windows-$1-$configuration.log" out="$target\\out\\vs$1\\$configuration" result=0
  remote "\"C:\\Program Files\\Microsoft Visual Studio\\$2\\Enterprise\\MSBuild\\Current\\Bin\\amd64\\MSBuild.exe\" $target\\MultiStreamMonitor_vs$1.sln /m:4 /nologo /v:minimal /p:Configuration=$configuration /p:Platform=x64" \
    >"$log" 2>&1 || result=1
  echo "VS $1 $configuration: $([ $result = 0 ] && echo built || echo FAILED), $(grep -c 'warning' "$log" || true) warnings"
  if [ $result != 0 ]; then grep -E 'error' "$log" | sort -u | head -20; return 1; fi
  if [ "$test" = test ]; then
    remote "cd /d $target & python scripts\\windows_tests.py $out $3" >>"$log" 2>&1 || result=1
    grep -E '^(FAILED|[0-9]+ of)' "$log" | sed "s/^/VS $1 $configuration: /"
  fi
  return $result
}
build 2022 2022 100 & a=$!
build 2026 18 200 & b=$!
wait $a; ra=$?
wait $b; rb=$?
if [ -n "$package" ] && [ $ra = 0 ]; then
  name=MultiStreamMonitor-$(sed -n 's/^project(MultiStreamMonitor VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")-win64
  # With the runtime library of Visual C++, so that nothing has to be installed
  remote "powershell -NoProfile -ExecutionPolicy Bypass -File $target\\scripts\\windows_package.ps1 -Build $target\\out\\vs2022\\$configuration -Name $name"
  mkdir -p "$root/dist"
  remote "type $target\\out\\$name.zip" >"$root/dist/$name.zip"
  ls -l "$root/dist/$name.zip"
fi
exit $((ra || rb))

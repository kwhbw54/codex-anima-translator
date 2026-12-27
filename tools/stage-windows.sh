#!/usr/bin/env bash
# Add Qt plugins, QML and the transitive runtime DLLs to a fresh CMake install.
# Run in MSYS2 UCRT64. Never copy the build directory or a user's profile.
set -euo pipefail
export LC_ALL=C
build=${1:?Windows build directory required}
out=${2:?Empty destination required}
qt=${3:-"${MINGW_PREFIX:?Run from UCRT64}/share/qt6"}
bin=${4:-"$MINGW_PREFIX/bin"}
compiler_bin=${5:-"$bin"}
objdump=${OBJDUMP:-objdump}

mkdir "$out"
cmake --install "$build" --component WindowsApp --prefix "$out"
test -s "$out/CACT-Windows-Prototype.exe"
test -s "$out/cact-windows-chat-capture.exe"
test -s "$out/python/python.exe"
test -s "$out/doc/index.html"
cp "$bin/tesseract.exe" "$out/"
mkdir "$out/tessdata"
cp "$bin"/../share/tessdata/{jpn,eng,kor,chi_tra}.traineddata "$out/tessdata/"
mkdir "$out/qml"
for module in QtQml QtQuick QtCore Qt; do
    cp -R "$qt/qml/$module" "$out/qml/"
done
for plugin in platforms/qwindows sqldrivers/qsqlite tls/qschannelbackend; do
    mkdir -p "$out/plugins/${plugin%/*}"
    cp "$qt/plugins/$plugin.dll" "$out/plugins/$plugin.dll"
done
printf '[Paths]\nPrefix = .\nPlugins = plugins\nQmlImports = qml\n' > "$out/qt.conf"

# Resolve only imports provided by this toolchain. Windows supplies system DLLs.
# Python ships its own isolated runtime, so do not resolve its DLLs against Qt.
mapfile -d '' -t pending < <(find "$out/plugins" "$out/qml" -iname '*.dll' -print0)
pending+=("$out"/*.exe)
declare -A libraries=()
for file in "$bin"/*.dll "$compiler_bin"/lib{gcc_s_seh-1,stdc++-6,winpthread-1}.dll; do
    [[ -f $file ]] || continue
    name=${file##*/}
    libraries[${name,,}]=$file
done
sources=()
while (( ${#pending[@]} )); do
    imports=$("$objdump" -p "${pending[@]}" | awk '/DLL Name:/{sub(/\r$/, "", $3); print tolower($3)}' | sort -u)
    pending=()
    for name in $imports; do
        file=${libraries[$name]:-}
        [[ -n $file ]] || continue
        cp "$file" "$out/"
        pending+=("$file")
        sources+=("$file")
        unset 'libraries[$name]'
    done
done
test -s "$out/Qt6Quick.dll"
test -s "$out/Qt6Network.dll"
test -s "$out/Qt6Sql.dll"
for dll in libgcc_s_seh-1 libstdc++-6 libwinpthread-1; do
    test -s "$out/$dll.dll" || { echo "Missing $dll.dll" >&2; exit 1; }
done
if [[ ${MSYSTEM:-} == UCRT64 ]]; then
    mkdir "$out/licenses"
    mapfile -d '' -t qt_payload < <(find "$qt/qml/QtQml" "$qt/qml/QtQuick" "$qt/qml/QtCore" "$qt/qml/Qt" -type f -print0)
    pacman -Qoq "${sources[@]}" "${qt_payload[@]}" \
        "$qt/plugins/platforms/qwindows.dll" "$qt/plugins/sqldrivers/qsqlite.dll" "$qt/plugins/tls/qschannelbackend.dll" \
        "$bin/tesseract.exe" "$MINGW_PREFIX"/share/tessdata/{jpn,eng,kor,chi_tra}.traineddata \
        | sort -u > "$out/licenses/packages.txt"
    mapfile -t packages < "$out/licenses/packages.txt"
    pacman -Q "${packages[@]}" > "$out/licenses/packages-versions.txt"
    pacman -Qi "${packages[@]}" > "$out/licenses/packages-details.txt"
    while read -r package; do
        folder="$MINGW_PREFIX/share/licenses/${package#mingw-w64-ucrt-x86_64-}"
        if [[ -d $folder ]]; then cp -R "$folder" "$out/licenses/"; fi
    done < "$out/licenses/packages.txt"
    test -d "$out/licenses/qt6-base"
    test -d "$out/licenses/qt6-declarative"
    (cd "$out" && find . -type f -printf "%P\n" | LC_ALL=C sort) > "$out/licenses/payload-files.txt"
fi

# Test the actual installer in a clean Windows runner. Do not start live capture.
param([Parameter(Mandatory)][string]$Installer)
$ErrorActionPreference = 'Stop'
$root = Join-Path $env:RUNNER_TEMP "CACT test $([guid]::NewGuid())"
$install = Join-Path $root '日本語 CACT'
New-Item -ItemType Directory -Path $root | Out-Null
$runtimeTest = Resolve-Path 'tests/windows_auth_runtime_test.py'
$guide = Get-FileHash 'doc/index.html'

function Invoke-CheckedProgram([string]$File, [string]$Arguments) {
    $process = Start-Process -FilePath $File -ArgumentList $Arguments -WorkingDirectory $root -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "$File exited with $($process.ExitCode)" }
}

Invoke-CheckedProgram $Installer "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /DIR=`"$install`""
$exe = Join-Path $install 'CACT-Windows-Prototype.exe'
$html = Join-Path $install 'doc/index.html'
$uninstall = Join-Path $install 'unins000.exe'
try {
    foreach ($file in @('CACT-Windows-Prototype.exe', 'cact-windows-chat-capture.exe', 'CACT-Local-LLM.cmd',
            'CACT-ChatGPT-Test.cmd', 'cact-openai-connection.py', 'python/python.exe', 'plugins/platforms/qwindows.dll',
            'plugins/sqldrivers/qsqlite.dll', 'plugins/tls/qschannelbackend.dll', 'qml/QtQuick/Controls/Basic/qmldir',
            'Qt6Quick.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll', 'libgcc_s_seh-1.dll', 'qt.conf', 'doc/index.html')) {
        if (!(Test-Path -LiteralPath (Join-Path $install $file) -PathType Leaf)) { throw "Missing $file" }
    }
    if ((Get-FileHash $html).Hash -ne $guide.Hash) { throw 'Installed guide differs from source' }
    $unexpected = Get-ChildItem $install -Recurse -File -Include 'wpcap.dll','Packet.dll','npcap*.exe','*-test.exe','*.dpapi','*.sqlite','*.log','*.pcap*'
    if ($unexpected) { throw "Unexpected files: $unexpected" }

    # Do not let a preinstalled Qt, MSYS2, or Python mask missing runtime dependencies.
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    Remove-Item Env:QT_PLUGIN_PATH,Env:QML_IMPORT_PATH,Env:QML2_IMPORT_PATH,Env:QT_QPA_PLATFORM_PLUGIN_PATH -ErrorAction SilentlyContinue
    $env:QT_QUICK_BACKEND = 'software'
    Invoke-CheckedProgram $exe '--self-test -platform windows'
    & (Join-Path $install 'python/python.exe') -B $runtimeTest
    if ($LASTEXITCODE -ne 0) { throw 'Installed authentication runtime failed' }
} finally {
    Invoke-CheckedProgram $uninstall '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART'
}
if ((Test-Path $exe) -or (Test-Path $html)) { throw 'Failed to uninstall CACT' }

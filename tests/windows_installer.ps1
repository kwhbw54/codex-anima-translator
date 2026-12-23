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
            'tesseract.exe', 'tessdata/jpn.traineddata', 'tessdata/eng.traineddata',
            'tessdata/kor.traineddata', 'tessdata/chi_tra.traineddata',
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
    Push-Location $install
    try {
        $languages = & .\tesseract.exe --tessdata-dir tessdata --list-langs
        if ($LASTEXITCODE -ne 0) { throw 'Installed Tesseract failed to start' }
        foreach ($language in 'jpn','eng','kor','chi_tra') {
            if ($languages -notcontains $language) { throw "Missing OCR language $language" }
        }
        # Exercise the actual stdin/stdout path with synthetic text, without reading the desktop.
        Add-Type -AssemblyName System.Drawing
        $bitmap = [Drawing.Bitmap]::new(560, 96)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        $font = [Drawing.Font]::new('Arial', 38)
        $ocr = [Diagnostics.Process]::new()
        try {
            $graphics.Clear([Drawing.Color]::White)
            $graphics.DrawString('NORTH GATE', $font, [Drawing.Brushes]::Black, 12, 12)
            $ocr.StartInfo.FileName = Join-Path $install 'tesseract.exe'
            $ocr.StartInfo.WorkingDirectory = $install
            $ocr.StartInfo.Arguments = 'stdin stdout --tessdata-dir tessdata -l jpn+eng+kor+chi_tra --psm 6'
            $ocr.StartInfo.UseShellExecute = $false
            $ocr.StartInfo.RedirectStandardInput = $true
            $ocr.StartInfo.RedirectStandardOutput = $true
            [void]$ocr.Start()
            $bitmap.Save($ocr.StandardInput.BaseStream, [Drawing.Imaging.ImageFormat]::Png)
            $ocr.StandardInput.Close()
            if (!$ocr.WaitForExit(30000)) { $ocr.Kill(); throw 'OCR timed out' }
            if ($ocr.ExitCode -ne 0 -or ($ocr.StandardOutput.ReadToEnd() -replace '\s','') -notmatch 'NORTHGATE') {
                throw 'Installed multilingual OCR failed on a synthetic image'
            }
        } finally {
            $ocr.Dispose()
            $font.Dispose()
            $graphics.Dispose()
            $bitmap.Dispose()
        }
    } finally { Pop-Location }
    & (Join-Path $install 'python/python.exe') -B $runtimeTest
    if ($LASTEXITCODE -ne 0) { throw 'Installed authentication runtime failed' }
} finally {
    Invoke-CheckedProgram $uninstall '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART'
}
if ((Test-Path $exe) -or (Test-Path $html)) { throw 'Failed to uninstall CACT' }

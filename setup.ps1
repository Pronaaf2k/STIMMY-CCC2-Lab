[CmdletBinding()]
param(
    [ValidateSet('Setup','Build','Flash','FlashHex','Doctor','Driver','BuildESP32','FlashESP32')]
    [string]$Action = 'Setup',
    [string]$DriverZip,
    [string]$EspPort
)

$ErrorActionPreference = 'Stop'
$project = $PSScriptRoot
$toolsDir = Join-Path $project '.tools'
$venvPython = Join-Path $toolsDir 'venv\Scripts\python.exe'
$driverUrl = 'https://www.st.com/en/development-tools/stsw-link009.html'
$env:PLATFORMIO_CORE_DIR = Join-Path $toolsDir 'platformio'
$env:PLATFORMIO_SETTING_ENABLE_TELEMETRY = 'No'

function Invoke-Checked {
    param([string]$Program, [string[]]$ProgramArguments)
    & $Program @ProgramArguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Program returned exit code $LASTEXITCODE. See the output above."
    }
}

function Find-Python {
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\Python\Python312\python.exe'),
        (Join-Path $env:ProgramFiles 'Python312\python.exe')
    )
    $existing = Get-Command python.exe -ErrorAction SilentlyContinue
    if ($existing -and $existing.Source -notlike '*\WindowsApps\*') { $candidates += $existing.Source }
    foreach ($candidate in $candidates) {
        if (!(Test-Path -LiteralPath $candidate)) { continue }
        try {
            $version = & $candidate -c 'import sys; print(int(sys.version_info >= (3, 9) and sys.version_info < (3, 14)))' 2>$null
            if ($LASTEXITCODE -eq 0 -and $version -eq '1') { return $candidate }
        } catch { continue }
    }
    $launcher = Get-Command py.exe -ErrorAction SilentlyContinue
    if ($launcher) {
        foreach ($version in @('-3.12','-3.11','-3.10','-3.13','-3.9')) {
            try {
                $path = & $launcher.Source $version -c 'import sys; print(sys.executable)' 2>$null
                if ($LASTEXITCODE -eq 0 -and $path -and (Test-Path -LiteralPath $path)) { return $path }
            } catch { continue }
        }
    }
    return $null
}

function Initialize-Toolchain {
    New-Item -ItemType Directory -Path $toolsDir -Force | Out-Null
    if (Test-Path -LiteralPath $venvPython) {
        $usable = $false
        try {
            $versionCheck = & $venvPython -c 'import sys; print(int(sys.version_info >= (3, 9) and sys.version_info < (3, 14)))' 2>$null
            $usable = $LASTEXITCODE -eq 0 -and $versionCheck -eq '1'
        } catch { $usable = $false }
        if (!$usable) {
            $backup = Join-Path $toolsDir ('venv-unusable-' + [Guid]::NewGuid().ToString('N'))
            Move-Item -LiteralPath (Join-Path $toolsDir 'venv') -Destination $backup
            Write-Host 'The existing local Python environment is unavailable. Creating a new one.' -ForegroundColor Yellow
        }
    }
    if (!(Test-Path -LiteralPath $venvPython)) {
        $pythonPath = Find-Python
        if (!$pythonPath) {
            Write-Host 'Installing Python 3.12 using Windows Package Manager...' -ForegroundColor Cyan
            $winget = Get-Command winget.exe -ErrorAction SilentlyContinue
            if (!$winget) { throw 'Windows Package Manager is missing. Install Python 3.12 from https://www.python.org/downloads/windows/ and rerun setup.' }
            Invoke-Checked $winget.Source @('install','--id','Python.Python.3.12','--exact','--scope','user','--accept-package-agreements','--accept-source-agreements','--disable-interactivity')
            $pythonPath = Find-Python
            if (!$pythonPath) { throw 'Python installed but was not found. Reopen PowerShell and rerun setup.' }
        }
        Write-Host 'Creating a project-local Python environment...' -ForegroundColor Cyan
        Invoke-Checked $pythonPath @('-m','venv',(Join-Path $toolsDir 'venv'))
    }
    $installed = & $venvPython -c "import importlib.util; print(importlib.util.find_spec('platformio') is not None)"
    $installedVersion = if ($installed -eq 'True') { & $venvPython -c 'import platformio; print(platformio.__version__)' }
    if ($installedVersion -ne '6.1.19') {
        Write-Host 'Installing PlatformIO 6.1.19...' -ForegroundColor Cyan
        Invoke-Checked $venvPython @('-m','pip','install','platformio==6.1.19')
    }
}

function Install-STDriver {
    if (!$DriverZip) {
        $bundledDriverZip = Join-Path $project 'drivers\stsw-link009.zip'
        if (Test-Path -LiteralPath $bundledDriverZip -PathType Leaf) {
            $DriverZip = $bundledDriverZip
        } else {
            Start-Process $driverUrl
            Write-Host 'Download the official STSW-LINK009 ZIP, then rerun -Action Driver -DriverZip with its path from an Administrator PowerShell.'
            return
        }
    }
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Open PowerShell as Administrator to install the signed USB driver, then rerun this command.'
    }
    $archive = (Resolve-Path -LiteralPath $DriverZip).Path
    $destination = Join-Path $toolsDir ('st-driver-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $destination -Force | Out-Null
    Expand-Archive -LiteralPath $archive -DestinationPath $destination
    $inf = Get-ChildItem -LiteralPath $destination -Recurse -Filter 'stlink*.inf'
    if (!$inf) { throw 'No ST-LINK INF files found. Use the official STSW-LINK009 driver ZIP.' }
    foreach ($file in $inf) { Invoke-Checked 'pnputil.exe' @('/add-driver', $file.FullName, '/install') }
    Write-Host 'Driver installation completed. Plug the ST-LINK into your PC.' -ForegroundColor Green
}

function Show-Doctor {
    Write-Host 'ST-LINK USB devices currently visible to Windows:' -ForegroundColor Cyan
    $devices = $null
    try {
        $devices = Get-PnpDevice -PresentOnly -ErrorAction Stop | Where-Object {
            $_.InstanceId -match 'VID_0483&PID_374[0-9A-F]' -or $_.FriendlyName -match 'ST.?LINK|STM32.*Debug'
        }
        if ($devices) { $devices | Format-Table Status, Class, FriendlyName -AutoSize }
        else { Write-Host 'No ST-LINK detected. Plug it in, check Device Manager, and install STSW-LINK009 if needed.' }
    } catch {
        Write-Host 'Windows did not permit USB device enumeration here. Open Device Manager to inspect the ST-LINK.' -ForegroundColor Yellow
    }
    if (Test-Path -LiteralPath $venvPython) { Invoke-Checked $venvPython @('-m','platformio','--version') }
    Write-Host "Official ST driver: $driverUrl"
}

function Flash-PrebuiltHex {
    $openocdDir = Join-Path $env:PLATFORMIO_CORE_DIR 'packages\tool-openocd'
    $openocd = Join-Path $openocdDir 'bin\openocd.exe'
    $scripts = Join-Path $openocdDir 'openocd\scripts'
    $hex = Join-Path $project 'firmware\zoneguard.hex'
    if (!(Test-Path -LiteralPath $openocd) -or !(Test-Path -LiteralPath $scripts)) {
        throw 'OpenOCD was not found. Run setup.ps1 once first.'
    }
    if (!(Test-Path -LiteralPath $hex)) { throw 'Compiled firmware/zoneguard.hex was not found.' }

    Write-Host 'Flashing the supplied HEX over SWD. Keep the Blue Pill powered with BOOT0 at 0.' -ForegroundColor Cyan
    Invoke-Checked $openocd @('-s', $scripts, '-f', 'interface/stlink.cfg', '-c', 'transport select swd', '-f', 'target/stm32f1x.cfg', '-c', 'reset_config none', '-c', 'adapter speed 100', '-c', 'program firmware/zoneguard.hex verify reset exit')
    Write-Host 'HEX upload and verification completed.' -ForegroundColor Green
}

function Build-ESP32 {
    param([switch]$Upload)
    if ($Upload -and $EspPort -notmatch '^COM[1-9][0-9]*$') {
        throw 'Specify the ESP32 USB serial port using -EspPort COM<number>. Check Device Manager or run python -m serial.tools.list_ports.'
    }
    Initialize-Toolchain
    Write-Host 'Compiling the ESP32 Wi-Fi dashboard...' -ForegroundColor Cyan
    $espProject = Join-Path $project 'esp32'
    Invoke-Checked $venvPython @('-m','platformio','run','-d',$espProject,'-e','esp32dev')
    $espBuild = Join-Path $espProject '.pio\build\esp32dev'
    $esptool = Join-Path $env:PLATFORMIO_CORE_DIR 'packages\tool-esptoolpy\esptool.py'
    $bootApp = Join-Path $env:PLATFORMIO_CORE_DIR 'packages\framework-arduinoespressif32\tools\partitions\boot_app0.bin'
    $image = Join-Path $project 'firmware\stimmy-esp32.bin'
    Invoke-Checked $venvPython @($esptool,'--chip','esp32','merge_bin','-o',$image,'--flash_mode','dio','--flash_freq','40m','--flash_size','4MB','0x1000',(Join-Path $espBuild 'bootloader.bin'),'0x8000',(Join-Path $espBuild 'partitions.bin'),'0xE000',$bootApp,'0x10000',(Join-Path $espBuild 'firmware.bin'))
    Write-Host "Complete ESP32 flash image: $image" -ForegroundColor Green
    if ($Upload) {
        Invoke-Checked $venvPython @('-m','platformio','run','-d',$espProject,'-e','esp32dev','-t','upload','--upload-port',$EspPort)
        Write-Host 'ESP32 upload complete. Connect to STIMMY-LAB and open http://192.168.4.1.' -ForegroundColor Green
    }
}

Push-Location -LiteralPath $project
try {
    Write-Host 'ZONEGUARD / STM32F103C8T6' -ForegroundColor Cyan
    if ($Action -eq 'Driver') { Install-STDriver; return }
    if ($Action -eq 'Doctor') { Show-Doctor; return }
    if ($Action -eq 'FlashHex') { Flash-PrebuiltHex; return }
    if ($Action -eq 'BuildESP32' -or $Action -eq 'FlashESP32') { Build-ESP32 -Upload:($Action -eq 'FlashESP32'); return }

    Initialize-Toolchain
    Write-Host 'Downloading STM32Cube HAL and ARM GCC as needed, then compiling firmware...' -ForegroundColor Cyan
    Invoke-Checked $venvPython @('-m','platformio','run','-e','bluepill')
    $binary = Join-Path $project '.pio\build\bluepill\firmware.bin'
    if (!(Test-Path -LiteralPath $binary)) { throw 'Build finished but the expected firmware.bin was not created.' }
    Copy-Item -LiteralPath $binary -Destination (Join-Path $project 'firmware\zoneguard.bin') -Force
    $objcopy = Join-Path $env:PLATFORMIO_CORE_DIR 'packages\toolchain-gccarmnoneeabi\bin\arm-none-eabi-objcopy.exe'
    Invoke-Checked $objcopy @('-O','ihex',(Join-Path $project '.pio\build\bluepill\firmware.elf'),(Join-Path $project 'firmware\zoneguard.hex'))
    Write-Host "Firmware ready: $binary" -ForegroundColor Green

    if ($Action -eq 'Setup') {
        Write-Host 'Preparing the ST-LINK / OpenOCD uploader...' -ForegroundColor Cyan
        Invoke-Checked $venvPython @('-m','platformio','pkg','install','--global','--tool','platformio/tool-openocd@~3.1200.0')
    }

    if ($Action -eq 'Flash') {
        Write-Host 'Uploading through ST-LINK / SWD. Keep the board powered and BOOT0 at 0.' -ForegroundColor Cyan
        Invoke-Checked $venvPython @('-m','platformio','run','-e','bluepill','-t','upload')
        Write-Host 'Upload complete. Press RESET on the Blue Pill if necessary.' -ForegroundColor Green
    } elseif ($Action -eq 'Setup') {
        Write-Host 'Setup complete. Install the official ST-LINK driver before connecting the programmer if Windows does not already have it.' -ForegroundColor Green
        Write-Host 'The driver is included in drivers\stsw-link009.zip. Right-click Install-STLINK.cmd and select Run as administrator.'
        Write-Host "Official driver source: $driverUrl"
        Write-Host 'Next: follow index.html, then rerun this script with -Action Flash.'
    }
} finally { Pop-Location }

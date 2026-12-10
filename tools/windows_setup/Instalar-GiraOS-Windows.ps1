#Requires -Version 5.1
<#
.SYNOPSIS
    Instalador Windows para o GiraOS Elite v4.5.0 (Dell Inspiron 15 5558 e PCs UEFI x86-64).
.DESCRIPTION
    Executa todas as barreiras de seguranca do GiraOS Setup diretamente no Windows 10/11:
      - Verificacao de Administrador, firmware UEFI, carregador AC, BitLocker e Secure Boot;
      - Desativacao da Inicializacao Rapida (HiberbootEnabled = 0) antes de tocar na ESP/disco;
      - Backup automatico do BCD (bcdedit /export) em C:\Program Files\GiraOS\Logs;
      - Verificacao SHA-256 do BOOTX64.EFI gravado na ESP ou no Pendrive Live USB;
      - Geracao de giraos.cfg com modo escolhido (LiveUSB, DualBoot, Remover ou Simular).
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\Instalar-GiraOS-Windows.ps1 -Modo Simular -EfiPath .\BOOTX64.EFI
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\Instalar-GiraOS-Windows.ps1 -Modo LiveUSB -UsbLetra E -EfiPath .\BOOTX64.EFI
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\Instalar-GiraOS-Windows.ps1 -Modo DualBoot -EfiPath .\BOOTX64.EFI -MenuSegundos 8
#>
[CmdletBinding()]
param(
    [ValidateSet("Simular", "LiveUSB", "DualBoot", "Remover")]
    [string]$Modo = "Simular",
    [string]$EfiPath = ".\BOOTX64.EFI",
    [string]$UsbLetra = "",
    [ValidateRange(3, 30)]
    [int]$MenuSegundos = 8,
    [string]$Usuario = "usuario",
    [string]$LogDir = "C:\Program Files\GiraOS\Logs"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Stamp = Get-Date -Format "yyyy-MM-dd_HH'h'mm'm'ss"
if (-not (Test-Path $LogDir)) { New-Item -ItemType Directory -Path $LogDir -Force | Out-Null }
$LogFile = Join-Path $LogDir "instalador-ps1-$Stamp.log"

function Write-Log {
    param([string]$Level, [string]$Msg)
    $line = "[{0}] [{1}] {2}" -f (Get-Date -Format "HH:mm:ss"), $Level, $Msg
    Add-Content -Path $LogFile -Value $line -Encoding UTF8
    switch ($Level) {
        "ERRO"  { Write-Host $line -ForegroundColor Red }
        "AVISO" { Write-Host $line -ForegroundColor Yellow }
        "OK"    { Write-Host $line -ForegroundColor Green }
        default { Write-Host $line -ForegroundColor Cyan }
    }
}

function Test-IsAdmin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $p = New-Object Security.Principal.WindowsPrincipal($id)
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Test-PeX64Efi {
    param([string]$Path)
    if (-not (Test-Path $Path)) { return $false }
    $bytes = [System.IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 256) { return $false }
    if ($bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A) { return $false } # MZ
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($pe -lt 0 -or $pe + 26 -ge $bytes.Length) { return $false }
    if ($bytes[$pe] -ne 0x50 -or $bytes[$pe+1] -ne 0x45) { return $false } # PE
    $machine = [BitConverter]::ToUInt16($bytes, $pe + 4)
    $magic   = [BitConverter]::ToUInt16($bytes, $pe + 24)
    $subsys  = [BitConverter]::ToUInt16($bytes, $pe + 92)
    return ($machine -eq 0x8664 -and $magic -eq 0x020B -and $subsys -eq 10) # AMD64 + PE32+ + EFI_APPLICATION
}

function Get-PreflightStatus {
    $info = [ordered]@{
        Admin       = Test-IsAdmin
        UEFI        = $false
        SecureBoot  = $null
        BitLocker   = $false
        ACConnected = $true
        Modelo      = ""
    }
    try {
        $cs = Get-CimInstance Win32_ComputerSystem
        $info.Modelo = "$($cs.Manufacturer) $($cs.Model)".Trim()
    } catch {}
    try {
        $sb = Confirm-SecureBootUEFI
        $info.UEFI = $true
        $info.SecureBoot = [bool]$sb
    } catch {
        # Se Confirm-SecureBootUEFI lanca PlatformNotSupportedException, pode ser BIOS Legacy
        if ($_.Exception.Message -match "not supported") { $info.UEFI = $false }
        else { $info.UEFI = (Test-Path "HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State") }
    }
    try {
        $bat = Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue
        if ($bat) {
            # BatteryStatus 2 = AC conectado
            $info.ACConnected = (@($bat | Where-Object { $_.BatteryStatus -eq 2 }).Count -gt 0)
        }
    } catch {}
    try {
        $bde = & "$env:SystemRoot\System32\manage-bde.exe" -status C: 2>&1 | Out-String
        if ($bde -match "Protection On|Prote.{1,4}o Ativada|Percentage Encrypted:\s*[1-9]") {
            $info.BitLocker = $true
        }
    } catch {}
    return $info
}

Write-Log "INFO" "=== GiraOS Elite v4.5.0 — Instalador Windows (PowerShell) ==="
Write-Log "INFO" "Modo: $Modo | Log: $LogFile"

$pf = Get-PreflightStatus
Write-Log "INFO" "Maquina: $($pf.Modelo) | Admin=$($pf.Admin) | UEFI=$($pf.UEFI) | SecureBoot=$($pf.SecureBoot) | BitLocker=$($pf.BitLocker) | AC=$($pf.ACConnected)"

if ($Modo -ne "Simular" -and -not $pf.Admin) {
    Write-Log "ERRO" "Execute o PowerShell como Administrador para o modo $Modo."
    exit 1
}

if ($Modo -in @("DualBoot", "LiveUSB", "Simular")) {
    if (-not (Test-PeX64Efi -Path $EfiPath)) {
        Write-Log "ERRO" "BOOTX64.EFI ausente ou invalido em '$EfiPath' (esperado PE32+ x86-64 EFI). Baixe o artefato do CI ou compile com bash build.sh."
        if ($Modo -ne "Simular") { exit 1 }
    } else {
        $efiHash = (Get-FileHash -Path $EfiPath -Algorithm SHA256).Hash.ToLower()
        Write-Log "OK" "BOOTX64.EFI valido: $EfiPath (SHA-256: $efiHash)"
    }
}

if ($Modo -eq "DualBoot") {
    if (-not $pf.UEFI)       { Write-Log "ERRO" "Firmware UEFI nao detectado. Dual boot requer UEFI + GPT."; exit 1 }
    if (-not $pf.ACConnected){ Write-Log "ERRO" "Conecte o carregador AC antes de instalar no SSD (protecao Dell 5558)."; exit 1 }
    if ($pf.BitLocker)       { Write-Log "ERRO" "BitLocker ativo em C:. Suspenda com: manage-bde -protectors -disable C:"; exit 1 }
    if ($pf.SecureBoot -eq $true) { Write-Log "ERRO" "Secure Boot ativo. Desative na BIOS (Dell: F2 -> Secure Boot -> Disabled)."; exit 1 }
}

if ($Modo -eq "Simular") {
    Write-Log "OK" "Simulacao concluida sem alterar o sistema. Consulte o log em $LogFile."
    exit 0
}

if ($Modo -eq "LiveUSB") {
    if (-not $UsbLetra -or $UsbLetra.Length -ne 1) {
        Write-Log "ERRO" "Informe a letra do pendrive FAT32 com -UsbLetra (ex.: -UsbLetra E)."
        exit 1
    }
    $vol = Get-Volume -DriveLetter $UsbLetra -ErrorAction Stop
    if ($vol.DriveType -ne "Removable" -or $vol.FileSystem -ne "FAT32") {
        Write-Log "ERRO" "Unidade ${UsbLetra}: precisa ser Removivel e FAT32 (atual: $($vol.DriveType) / $($vol.FileSystem))."
        exit 1
    }
    $root = "${UsbLetra}:\"
    New-Item -ItemType Directory -Path (Join-Path $root "EFI\BOOT") -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $root "giraos_disk") -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $root "GiraOS-Logs") -Force | Out-Null
    $dstEfi = Join-Path $root "EFI\BOOT\BOOTX64.EFI"
    Copy-Item -Path $EfiPath -Destination $dstEfi -Force
    $dstHash = (Get-FileHash -Path $dstEfi -Algorithm SHA256).Hash.ToLower()
    if ($dstHash -ne $efiHash) { Write-Log "ERRO" "SHA-256 do BOOTX64.EFI no pendrive divergiu!"; exit 1 }
    $cfg = @(
        "# GiraOS Elite v4.5.0 — Pendrive Live USB"
        "modo=live"
        "usuario=$Usuario"
        "menu=$MenuSegundos"
    ) -join "`n"
    Set-Content -Path (Join-Path $root "EFI\BOOT\giraos.cfg") -Value $cfg -Encoding UTF8 -NoNewline
    Write-Log "OK" "Pendrive Live USB pronto em ${UsbLetra}: (SHA-256 verificado). Reinicie e aperte F12 (UEFI Boot)."
    exit 0
}

# Backup obrigatorio do BCD e desativacao da Inicializacao Rapida antes de tocar na ESP/BCD
$bcdBackup = Join-Path $LogDir "BCD-backup-$Stamp.bcd"
Write-Log "INFO" "Desativando Inicializacao Rapida (HiberbootEnabled = 0)..."
& "$env:SystemRoot\System32\reg.exe" add "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power" /v HiberbootEnabled /t REG_DWORD /d 0 /f | Out-Null
Write-Log "INFO" "Exportando backup do BCD para $bcdBackup..."
& "$env:SystemRoot\System32\bcdedit.exe" /export "$bcdBackup" | Out-Null
if ($LASTEXITCODE -ne 0) { Write-Log "ERRO" "Falha ao exportar backup do BCD. Abortando."; exit 1 }
Write-Log "OK" "Backup do BCD salvo em $bcdBackup"

# Monta ESP em letra livre
$espLetter = @("S","T","U","V","W","X","Y","Z") | Where-Object { -not (Test-Path "${_}:\") } | Select-Object -First 1
if (-not $espLetter) { Write-Log "ERRO" "Nenhuma letra livre para montar a ESP."; exit 1 }
& "$env:SystemRoot\System32\mountvol.exe" "${espLetter}:" /S | Out-Null
if ($LASTEXITCODE -ne 0) { Write-Log "ERRO" "Falha ao montar a particao EFI (mountvol /S)."; exit 1 }

try {
    $espDir = "${espLetter}:\EFI\GiraOS"
    if ($Modo -eq "DualBoot") {
        New-Item -ItemType Directory -Path (Join-Path $espDir "logs") -Force | Out-Null
        $dstEfi = Join-Path $espDir "BOOTX64.EFI"
        Copy-Item -Path $EfiPath -Destination $dstEfi -Force
        $dstHash = (Get-FileHash -Path $dstEfi -Algorithm SHA256).Hash.ToLower()
        if ($dstHash -ne $efiHash) { Remove-Item -Path $dstEfi -Force; throw "SHA-256 na ESP divergiu!" }
        $cfg = @(
            "# GiraOS Elite v4.5.0 — Dual Boot (Windows preservado)"
            "modo=dualboot"
            "usuario=$Usuario"
            "menu=$MenuSegundos"
        ) -join "`n"
        Set-Content -Path (Join-Path $espDir "giraos.cfg") -Value $cfg -Encoding UTF8 -NoNewline
        Write-Log "OK" "BOOTX64.EFI + giraos.cfg gravados e verificados na ESP (SHA-256: $dstHash)."

        $copyOut = & "$env:SystemRoot\System32\bcdedit.exe" /copy "{bootmgr}" /d "GiraOS Elite" 2>&1 | Out-String
        if ($copyOut -match "(\{[0-9a-fA-F\-]{36}\})") {
            $guid = $Matches[1]
            & "$env:SystemRoot\System32\bcdedit.exe" /set $guid path "\EFI\GiraOS\BOOTX64.EFI" | Out-Null
            & "$env:SystemRoot\System32\bcdedit.exe" /set "{fwbootmgr}" displayorder $guid /addfirst | Out-Null
            Write-Log "OK" "Entrada UEFI criada ($guid -> \EFI\GiraOS\BOOTX64.EFI). Se nao aparecer no Dell: F2 -> Boot Sequence -> Add Boot Option."
        } else {
            Write-Log "AVISO" "bcdedit nao retornou GUID; adicione \EFI\GiraOS\BOOTX64.EFI manualmente na BIOS Dell (F2 -> Boot Sequence)."
        }
    } elseif ($Modo -eq "Remover") {
        if (Test-Path $espDir) { Remove-Item -Path $espDir -Recurse -Force; Write-Log "OK" "Pasta \EFI\GiraOS removida da ESP." }
        $fw = & "$env:SystemRoot\System32\bcdedit.exe" /enum firmware 2>&1 | Out-String
        $cur = ""
        foreach ($ln in ($fw -split "`r?`n")) {
            if ($ln -match "(\{[0-9a-fA-F\-]{36}\})" -and $ln -match "identif") { $cur = $Matches[1] }
            if ($cur -and $ln -match "GiraOS") {
                & "$env:SystemRoot\System32\bcdedit.exe" /delete $cur | Out-Null
                Write-Log "OK" "Entrada UEFI $cur removida."
                $cur = ""
            }
        }
    }
} finally {
    & "$env:SystemRoot\System32\mountvol.exe" "${espLetter}:" /D | Out-Null
}
Write-Log "OK" "Operacao '$Modo' finalizada com sucesso."

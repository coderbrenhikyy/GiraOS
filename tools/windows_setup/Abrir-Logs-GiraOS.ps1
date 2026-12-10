<#
.SYNOPSIS
    Coleta e analisa automaticamente os logs da Caixa-Preta (Flight Recorder) do GiraOS Elite no Windows.
.DESCRIPTION
    Procura voo-atual.log, voo-anterior.log, erros-anomalias.log e diagnostico-*.md em:
      1. Particao FAT32 "GIRAOS_DATA" (ou qualquer unidade/pendrive com pasta GiraOS-Logs\)
      2. Pasta sincronizada C:\Program Files\GiraOS\Logs\
      3. Particao EFI (ESP) em \EFI\GiraOS\logs\ (montada temporariamente via mountvol se executado como Administrador)
    Copia os arquivos mais recentes para a Area de Trabalho (%USERPROFILE%\Desktop\GiraOS-Logs\) e C:\Program Files\GiraOS\Logs\,
    exibe um resumo colorido de erros, anomalias de UI, cliques nao tratados/frustracao, stalls e panicos,
    e abre o arquivo de triagem automaticamente.
#>
[CmdletBinding()]
param(
    [switch]$NaoAbrirEditor,
    [string]$DestinoDesktop = (Join-Path ([Environment]::GetFolderPath("Desktop")) "GiraOS-Logs"),
    [string]$DestinoSistema = "C:\Program Files\GiraOS\Logs"
)

$ErrorActionPreference = "SilentlyContinue"
$Host.UI.RawUI.WindowTitle = "GiraOS Elite — Coletor e Analisador de Logs (Caixa-Preta)"

Write-Host "========================================================================" -ForegroundColor Cyan
Write-Host "  GiraOS Elite v4.7.1 — Coletor Automatico de Logs (Caixa-Preta)" -ForegroundColor Cyan
Write-Host "========================================================================" -ForegroundColor Cyan
Write-Host ""

$origens = @()

# 1. Procura em todas as unidades montadas (GIRAOS_DATA, pendrive Live, discos secundarios)
Get-PSDrive -PSProvider FileSystem | ForEach-Object {
    $root = $_.Root
    $cand = Join-Path $root "GiraOS-Logs"
    if (Test-Path $cand) {
        $origens += [PSCustomObject]@{ Tipo = "Unidade ($root)"; Caminho = $cand }
    }
}

# 2. Pasta ja copiada pela tarefa agendada do GiraOS Setup
if (Test-Path $DestinoSistema) {
    $subData = Join-Path $DestinoSistema "GiraOS-Data"
    if (Test-Path $subData) {
        $origens += [PSCustomObject]@{ Tipo = "Cache Windows (C:\Program Files\GiraOS\Logs\GiraOS-Data)"; Caminho = $subData }
    }
    $origens += [PSCustomObject]@{ Tipo = "Cache Windows (C:\Program Files\GiraOS\Logs)"; Caminho = $DestinoSistema }
}

# 3. Se for Administrador, monta temporariamente a particao EFI (ESP) para coletar \EFI\GiraOS\logs
$isAdmin = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)
$espLetter = $null
if ($isAdmin) {
    foreach ($l in @("Z","Y","X","W","V")) {
        if (-not (Test-Path "${l}:\")) { $espLetter = "${l}:"; break }
    }
    if ($espLetter) {
        & mountvol $espLetter /S | Out-Null
        if ($LASTEXITCODE -eq 0) {
            $espLogs = Join-Path "$espLetter\" "EFI\GiraOS\logs"
            if (Test-Path $espLogs) {
                $origens += [PSCustomObject]@{ Tipo = "Particao EFI ($espLetter\EFI\GiraOS\logs)"; Caminho = $espLogs }
            }
        } else {
            $espLetter = $null
        }
    }
} else {
    Write-Host "[Dica] Execute como Administrador se quiser tambem ler a particao oculta EFI (ESP)." -ForegroundColor DarkYellow
}

if ($origens.Count -eq 0) {
    Write-Host "[AVISO] Nenhuma pasta GiraOS-Logs foi encontrada." -ForegroundColor Yellow
    Write-Host "Verifique se a particao GIRAOS_DATA ou o pendrive do GiraOS esta conectado." -ForegroundColor Yellow
    exit 1
}

New-Item -ItemType Directory -Path $DestinoDesktop -Force | Out-Null
New-Item -ItemType Directory -Path $DestinoSistema -Force | Out-Null

$padroes = @("voo-atual.log", "voo-anterior.log", "erros-anomalias.log", "ultimo.md", "diagnostico-*.md")
$copiados = 0

foreach ($o in $origens) {
    Write-Host "-> Origem encontrada: $($o.Tipo) [$($o.Caminho)]" -ForegroundColor Green
    foreach ($p in $padroes) {
        Get-ChildItem -Path $o.Caminho -Filter $p -File | ForEach-Object {
            $dst1 = Join-Path $DestinoDesktop $_.Name
            $dst2 = Join-Path $DestinoSistema $_.Name
            # Mantem sempre a versao mais recente se o mesmo arquivo existir em mais de uma origem
            if (-not (Test-Path $dst1) -or ($_.LastWriteTime -gt (Get-Item $dst1).LastWriteTime)) {
                Copy-Item $_.FullName $dst1 -Force
                if ($_.FullName -ne $dst2) { Copy-Item $_.FullName $dst2 -Force }
                $copiados++
            }
        }
    }
}

# Desmonta a ESP se nos a montamos
if ($espLetter) {
    & mountvol $espLetter /D | Out-Null
}

Write-Host ""
Write-Host "Arquivos atualizados em: $DestinoDesktop ($copiados copiado(s))" -ForegroundColor Cyan

# Analise rapida automatica do voo-atual.log e erros-anomalias.log
$vooAtual = Join-Path $DestinoDesktop "voo-atual.log"
$errosLog = Join-Path $DestinoDesktop "erros-anomalias.log"

if (Test-Path $vooAtual) {
    $linhas = Get-Content $vooAtual
    $nFatal   = ($linhas | Where-Object { $_ -match "\[FATAL\]|\[PANIC" }).Count
    $nError   = ($linhas | Where-Object { $_ -match "\[ERROR\]" }).Count
    $nWarn    = ($linhas | Where-Object { $_ -match "\[WARN \]" }).Count
    $nAnomaly = ($linhas | Where-Object { $_ -match "\[ANOMALY\]" }).Count
    $nClicks  = ($linhas | Where-Object { $_ -match "\[CLICK  \]" }).Count
    $nStalls  = ($linhas | Where-Object { $_ -match "UI_STALL" }).Count
    $nMis     = ($linhas | Where-Object { $_ -match "OP_MISROUTE|INVARIANT_FAIL|UI_CLICK_BEHIND_MODAL|UI_INVALID_TARGET" }).Count

    Write-Host ""
    Write-Host "================ RESUMO INSTANTANEO DO ULTIMO BOOT ================" -ForegroundColor White
    Write-Host ("  Total de linhas  : {0}" -f $linhas.Count)
    Write-Host ("  Fatais / Panicos : {0}" -f $nFatal)   -ForegroundColor $(if ($nFatal -gt 0) { "Red" } else { "Green" })
    Write-Host ("  Erros            : {0}" -f $nError)   -ForegroundColor $(if ($nError -gt 0) { "Red" } else { "Green" })
    Write-Host ("  Anomalias de UI  : {0}" -f $nAnomaly) -ForegroundColor $(if ($nAnomaly -gt 0) { "Yellow" } else { "Green" })
    Write-Host ("  Desvios/Bugs UI  : {0}" -f $nMis)     -ForegroundColor $(if ($nMis -gt 0) { "Red" } else { "Green" })
    Write-Host ("  Avisos           : {0}" -f $nWarn)    -ForegroundColor $(if ($nWarn -gt 0) { "Yellow" } else { "Gray" })
    Write-Host ("  Cliques gravados : {0}" -f $nClicks)  -ForegroundColor Cyan
    Write-Host ("  Travamentos (UI) : {0}" -f $nStalls)  -ForegroundColor $(if ($nStalls -gt 0) { "Yellow" } else { "Green" })
    Write-Host "===================================================================" -ForegroundColor White

    $topProblemas = $linhas | Where-Object { $_ -match "\[FATAL\]|\[ERROR\]|\[ANOMALY\]|\[PANIC|UI_STALL" } | Select-Object -First 25
    if ($topProblemas.Count -gt 0) {
        Write-Host ""
        Write-Host "Primeiras 25 linhas criticas (erros / anomalias / travamentos):" -ForegroundColor Yellow
        $topProblemas | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
    } else {
        Write-Host "`nNenhum erro critico ou anomalia detectada neste boot!" -ForegroundColor Green
    }
}

if (-not $NaoAbrirEditor) {
    if (Test-Path $errosLog) { Start-Process notepad.exe $errosLog }
    elseif (Test-Path $vooAtual) { Start-Process notepad.exe $vooAtual }
}

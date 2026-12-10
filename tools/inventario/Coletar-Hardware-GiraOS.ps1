#Requires -Version 5.1
<#
.SYNOPSIS
    Coletor de hardware do GiraOS para Windows: PCI/USB, Bluetooth, Wi-Fi e GABARITO de redes.
    SOMENTE LEITURA.

.DESCRIPTION
    STATUS: NAO EXECUTADO no ambiente de desenvolvimento (sem Windows/PowerShell no container).
    Escrito e revisado por leitura; valide na maquina real antes de confiar na saida.

    Gera "GiraOS-Inventario-<AAAAMMDD-HHMMSS>.txt" (UTF-8 com BOM, para o Bloco de Notas do
    Windows abrir certo) na pasta do script, no estilo do log de pre-boot do GiraOS, e ACRESCENTA
    o que aquele log nao tem: dispositivos USB (VID:PID do Bluetooth), detalhes do adaptador
    Wi-Fi, redes reais ao redor (gabarito para comparar com o scanner do GiraOS) e um bloco final
    "=== PARA O GIRAOS ===" com linhas-chave prontas para colar.

    GARANTIAS (revisaveis lendo o codigo):
      - Nao altera configuracao, nao instala nada, nao baixa nada, nao usa internet.
      - Nao usa Invoke-Expression, Add-Type, Start-Transcript nem escreve no registro.
      - Unico arquivo escrito: o relatorio, na pasta de saida. (Se -PastaSaida nao existir, o
        script cria SO essa pasta.)
      - Comandos externos: apenas netsh.exe ("wlan show ...") e powercfg.exe ("/query",
        "/getactivescheme"), chamados por uma funcao que RECUSA qualquer outro argumento e
        qualquer argumento com "key=". Senhas de Wi-Fi nunca sao lidas.
      - Cada secao e independente: se uma falhar aparece "indisponivel: motivo" e o resto segue.

    AVISO DE VALIDACAO: este script foi escrito e revisado estaticamente (parser tree-sitter de
    PowerShell + leitura manual), mas NAO foi executado por quem o escreveu: o ambiente de
    desenvolvimento nao tem PowerShell. A primeira execucao no Inspiron e o teste de verdade.
    Se algo falhar, mande o relatorio mesmo assim: as falhas ficam descritas nele.

    PRIVACIDADE (padrao LIGADO): SSIDs e BSSIDs de redes vizinhas, MACs, IPs, nome do computador,
    nome do usuario e numeros de serie sao omitidos ou mascarados. Use -SemMascara so para uso
    local do dono (o arquivo entao contem nomes e enderecos reais: nao publique).

.PARAMETER SemMascara
    Desliga a mascara de privacidade (SSIDs/BSSIDs/MACs/IPs reais no arquivo). Numeros de serie
    continuam NAO sendo coletados.

.PARAMETER PastaSaida
    Pasta onde gravar o relatorio. Padrao: a pasta deste script.

.PARAMETER IncluirServicos
    Lista tambem os servicos relacionados (Bluetooth, WLAN, Qualcomm/Atheros, Dell...). Sem
    esta opcao so aparecem bthserv e WlanSvc.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\Coletar-Hardware-GiraOS.ps1
    (ExecutionPolicy Bypass vale so para este processo; nao muda a configuracao do Windows.)

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File .\Coletar-Hardware-GiraOS.ps1 -SemMascara -IncluirServicos
    (Recomendado: executar como Administrador e com a Localizacao do Windows ligada - sem isso
    o Windows 11 recente pode devolver a lista de redes vazia.)
#>
[CmdletBinding()]
param(
    [switch]$SemMascara,
    [string]$PastaSaida = '',
    [switch]$IncluirServicos
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$script:Versao = '1.0'
$script:Mask = (-not $SemMascara.IsPresent)
$script:Sb = New-Object System.Text.StringBuilder
$script:SecaoN = 0
$script:SecaoTotal = 8
$script:Falhas = New-Object System.Collections.Generic.List[string]
$script:Chaves = New-Object System.Collections.Generic.List[string]
$script:ChavesSet = New-Object 'System.Collections.Generic.HashSet[string]'
$script:SsidMap = New-Object 'System.Collections.Generic.Dictionary[string,string]'
$script:Cont = @{ Ssid = 0; Mac = 0; Ip = 0; UsbSerial = 0; BtAddr = 0; Nome = 0 }
$script:PnpCache = $null
$script:PnpErr = ''
$script:DriverMap = $null
$script:DriverMapErr = ''
$script:EncOem = $null
$script:UltimoNetsh = $null
$script:ModeloTxt = ''
$script:W = $null

# ---------------------------------------------------------------------------------------------
# Saida do relatorio
# ---------------------------------------------------------------------------------------------
function Add-Linha {
    param([string]$Texto = '')
    [void]$script:Sb.AppendLine($Texto)
}

function Add-Titulo {
    param([string]$Titulo)
    Add-Linha ('=== ' + $Titulo + ' ===')
}

function Add-Campo {
    param([string]$Rotulo, $Valor)
    $v = '(nao informado)'
    if ($null -ne $Valor -and ([string]$Valor).Trim() -ne '') { $v = ([string]$Valor).Trim() }
    Add-Linha ('{0,-16}: {1}' -f $Rotulo, $v)
}

function Add-Chave {
    param([string]$Nome, [string]$Valor)
    if ($script:ChavesSet.Add($Nome)) {
        $script:Chaves.Add($Nome + '=' + $Valor)
    }
}

function Get-ErroTexto {
    param($Erro)
    $m = ''
    try { $m = [string]$Erro.Exception.Message } catch { $m = '' }
    if ([string]::IsNullOrEmpty($m)) { $m = [string]$Erro }
    $m = ($m -replace '\s+', ' ').Trim()
    if ($m.Length -gt 220) { $m = $m.Substring(0, 220) + '...' }
    return $m
}

# Executa uma SECAO inteira; qualquer erro vira "indisponivel: motivo" e nao aborta o resto.
function Invoke-Secao {
    param([string]$Titulo, [scriptblock]$Corpo)
    $script:SecaoN++
    Write-Host ('[{0}/{1}] {2} ...' -f $script:SecaoN, $script:SecaoTotal, $Titulo)
    Add-Titulo $Titulo
    try {
        & $Corpo
    } catch {
        Add-Linha ('indisponivel: ' + (Get-ErroTexto $_))
        $script:Falhas.Add($Titulo)
    }
    Add-Linha ''
}

# Executa uma PARTE dentro de uma secao (erro vira uma linha "indisponivel").
function Invoke-Parte {
    param([string]$Rotulo, [scriptblock]$Corpo)
    try {
        & $Corpo
    } catch {
        Add-Linha ('  {0}: indisponivel: {1}' -f $Rotulo, (Get-ErroTexto $_))
        $script:Falhas.Add($Rotulo)
    }
}

# ---------------------------------------------------------------------------------------------
# Mascara de privacidade (todas as funcoes devolvem o texto original com -SemMascara)
# ---------------------------------------------------------------------------------------------
function Get-SsidAlias {
    param([string]$Nome)
    if (-not $script:Mask) { return $Nome }
    if ([string]::IsNullOrEmpty($Nome)) { return '(oculta)' }
    if (-not $script:SsidMap.ContainsKey($Nome)) {
        $script:SsidMap[$Nome] = ('Rede-{0:D2}' -f ($script:SsidMap.Count + 1))
        $script:Cont['Ssid'] = $script:Cont['Ssid'] + 1
    }
    return $script:SsidMap[$Nome]
}

# MAC aa:bb:cc:dd:ee:ff (ou com "-") -> aa:bb:cc:XX:XX:XX (mantem o fabricante/OUI)
function Hide-Mac {
    param([string]$Texto)
    if (-not $script:Mask -or [string]::IsNullOrEmpty($Texto)) { return $Texto }
    $pat = '(?i)(?<![0-9a-f])([0-9a-f]{2})([:-])([0-9a-f]{2})\2([0-9a-f]{2})\2[0-9a-f]{2}\2[0-9a-f]{2}\2[0-9a-f]{2}(?![0-9a-f])'
    $n = [regex]::Matches($Texto, $pat).Count
    if ($n -gt 0) { $script:Cont['Mac'] = $script:Cont['Mac'] + $n }
    return [regex]::Replace($Texto, $pat, '${1}${2}${3}${2}${4}${2}XX${2}XX${2}XX')
}

# 12 digitos hexadecimais seguidos (BD_ADDR do Bluetooth) -> 6 primeiros + XXXXXX
function Hide-Bt12 {
    param([string]$Texto)
    if (-not $script:Mask -or [string]::IsNullOrEmpty($Texto)) { return $Texto }
    $pat = '(?i)(?<![0-9a-f])([0-9a-f]{6})[0-9a-f]{6}(?![0-9a-f])'
    $n = [regex]::Matches($Texto, $pat).Count
    if ($n -gt 0) { $script:Cont['BtAddr'] = $script:Cont['BtAddr'] + $n }
    return [regex]::Replace($Texto, $pat, '${1}XXXXXX')
}

# Valores soltos (propriedades PnP, ids): MAC e enderecos Bluetooth embutidos em ids.
function Hide-Valor {
    param([string]$Texto)
    if (-not $script:Mask -or [string]::IsNullOrEmpty($Texto)) { return $Texto }
    $t = Hide-Mac $Texto
    $pat = '(?i)(DEV_|BLUETOOTH(?:LE)?DEVICE_)([0-9A-F]{6})[0-9A-F]{6}'
    $n = [regex]::Matches($t, $pat).Count
    if ($n -gt 0) { $script:Cont['BtAddr'] = $script:Cont['BtAddr'] + $n }
    return [regex]::Replace($t, $pat, '${1}${2}XXXXXX')
}

function Hide-Ip {
    param([string]$Ip)
    if (-not $script:Mask -or [string]::IsNullOrEmpty($Ip)) { return $Ip }
    $m = [regex]::Match($Ip, '^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$')
    if ($m.Success) {
        $script:Cont['Ip'] = $script:Cont['Ip'] + 1
        return ('x.x.x.' + $m.Groups[4].Value)
    }
    return '(ipv6-omitido)'
}

# InstanceId USB\VID_xxxx&PID_xxxx\<serial-ou-prefixo> -> sem o ultimo trecho (pode ser o numero de serie)
function Format-UsbId {
    param([string]$Id)
    if (-not $script:Mask) { return $Id }
    $p = $Id -split '\\'
    if ($p.Count -ge 3) {
        $script:Cont['UsbSerial'] = $script:Cont['UsbSerial'] + 1
        return ($p[0] + '\' + $p[1])
    }
    return $Id
}

# Saida do netsh (localizada: rotulos mudam com o idioma do Windows, entao a mascara trabalha
# por FORMA: linhas "SSID n : nome", MACs em qualquer linha e linhas cujo valor e um SSID conhecido).
function Hide-NetshText {
    param([string]$Texto)
    if (-not $script:Mask -or [string]::IsNullOrEmpty($Texto)) { return $Texto }
    $saida = New-Object System.Collections.Generic.List[string]
    foreach ($ln in ($Texto -split '\r?\n')) {
        $l = $ln
        $m = [regex]::Match($l, '^(\s*SSID(?:\s+\d+)?\s*:\s*)(.*?)\s*$')
        if ($m.Success) {
            $l = $m.Groups[1].Value + (Get-SsidAlias $m.Groups[2].Value)
        } else {
            $m2 = [regex]::Match($l, '^(\s*[^:]+:\s*)(.+?)\s*$')
            if ($m2.Success -and $script:SsidMap.ContainsKey($m2.Groups[2].Value)) {
                $l = $m2.Groups[1].Value + $script:SsidMap[$m2.Groups[2].Value]
            }
        }
        $l = Hide-Mac $l
        $l = [regex]::Replace($l, '(?i)\{?[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\}?', '{GUID-omitido}')
        $saida.Add($l)
    }
    return ($saida -join [Environment]::NewLine)
}

# Ultima passada sobre o relatorio inteiro (rede de seguranca).
function Hide-Final {
    param([string]$Texto)
    if (-not $script:Mask) { return $Texto }
    $t = Hide-Valor $Texto
    foreach ($nome in @($env:COMPUTERNAME, $env:USERNAME)) {
        if ([string]::IsNullOrEmpty($nome) -or $nome.Length -lt 3) { continue }
        # nome do computador igual a parte do modelo (ex.: "Inspiron"): nao substituir, estragaria o modelo
        if ($script:ModeloTxt -ne '' -and $script:ModeloTxt.IndexOf($nome, [System.StringComparison]::OrdinalIgnoreCase) -ge 0) { continue }
        $pat = '(?i)(?<![A-Za-z0-9])' + [regex]::Escape($nome) + '(?![A-Za-z0-9])'
        $n = [regex]::Matches($t, $pat).Count
        if ($n -gt 0) {
            $script:Cont['Nome'] = $script:Cont['Nome'] + $n
            $t = [regex]::Replace($t, $pat, '<omitido>')
        }
    }
    return $t
}

# ---------------------------------------------------------------------------------------------
# Utilitarios
# ---------------------------------------------------------------------------------------------
function Format-Num {
    param($Valor, [string]$Fmt = '0.0')
    return ([double]$Valor).ToString($Fmt, [System.Globalization.CultureInfo]::InvariantCulture)
}

function Format-Data {
    param($Data)
    if ($null -eq $Data) { return '' }
    try {
        return ([datetime]$Data).ToString('yyyy-MM-dd', [System.Globalization.CultureInfo]::InvariantCulture)
    } catch {
        return [string]$Data
    }
}

function Test-Admin {
    try {
        $id = [Security.Principal.WindowsIdentity]::GetCurrent()
        $p = New-Object Security.Principal.WindowsPrincipal($id)
        return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Get-CimLista {
    param([string]$Classe, [string]$Namespace = 'root\cimv2')
    return @(Get-CimInstance -Namespace $Namespace -ClassName $Classe -OperationTimeoutSec 30 -ErrorAction Stop)
}

function Format-Dado {
    param($Dado)
    if ($null -eq $Dado) { return '' }
    $s = ''
    if ($Dado -is [byte[]]) {
        if ($Dado.Length -eq 0) { return '(vazio)' }
        $n = [math]::Min($Dado.Length, 24)
        $hex = New-Object System.Text.StringBuilder
        for ($i = 0; $i -lt $n; $i++) { [void]$hex.Append($Dado[$i].ToString('X2')) }
        $s = 'hex:' + $hex.ToString()
        if ($Dado.Length -gt $n) { $s = $s + '...(' + $Dado.Length + ' bytes)' }
    } elseif ($Dado -is [array]) {
        $partes = New-Object System.Collections.Generic.List[string]
        foreach ($e in $Dado) { $partes.Add([string]$e) }
        $s = ($partes -join '; ')
    } else {
        $s = [string]$Dado
    }
    $s = ($s -replace '\s+', ' ').Trim()
    if ($s.Length -gt 180) { $s = $s.Substring(0, 180) + '...' }
    return $s
}

function Get-VidPid {
    param([string]$Id)
    $m = [regex]::Match($Id, '(?i)VID_([0-9A-F]{4})&PID_([0-9A-F]{4})(?:&MI_([0-9A-F]{2}))?')
    if (-not $m.Success) { return $null }
    $mi = ''
    if ($m.Groups[3].Success) { $mi = $m.Groups[3].Value.ToUpperInvariant() }
    return [pscustomobject]@{
        Vid    = $m.Groups[1].Value.ToUpperInvariant()
        ProdId = $m.Groups[2].Value.ToUpperInvariant()
        Mi     = $mi
    }
}

function Get-PciIds {
    param([string]$Id)
    $m = [regex]::Match($Id, '(?i)^PCI\\VEN_([0-9A-F]{4})&DEV_([0-9A-F]{4})(?:&SUBSYS_([0-9A-F]{8}))?(?:&REV_([0-9A-F]{2}))?')
    if (-not $m.Success) { return $null }
    $ven = $m.Groups[1].Value.ToUpperInvariant()
    $dev = $m.Groups[2].Value.ToUpperInvariant()
    $sub = ''
    $rev = ''
    if ($m.Groups[3].Success) { $sub = $m.Groups[3].Value.ToUpperInvariant() }
    if ($m.Groups[4].Success) { $rev = $m.Groups[4].Value.ToUpperInvariant() }
    $txt = 'VEN_' + $ven + '&DEV_' + $dev
    if ($sub -ne '') { $txt = $txt + '&SUBSYS_' + $sub }
    if ($rev -ne '') { $txt = $txt + '&REV_' + $rev }
    return [pscustomobject]@{ Ven = $ven; Dev = $dev; Subsys = $sub; Rev = $rev; Texto = $txt }
}

function Get-NomeVendor {
    param([string]$Vid)
    switch ($Vid.ToUpperInvariant()) {
        '1028' { return 'Dell' }
        '168C' { return 'Qualcomm Atheros' }
        '10EC' { return 'Realtek' }
        '8086' { return 'Intel' }
        '0CF3' { return 'Qualcomm Atheros' }
        '0489' { return 'Foxconn / Hon Hai' }
        '04CA' { return 'Lite-On' }
        '13D3' { return 'IMC Networks' }
        '0A5C' { return 'Broadcom' }
        '1D6B' { return 'Linux Foundation (hub raiz)' }
        default { return '' }
    }
}

# Lista de dispositivos PnP presentes (uma vez so; falha tambem fica em cache).
function Get-PnpPresentes {
    if ($null -ne $script:PnpCache) { return $script:PnpCache }
    if ($script:PnpErr -ne '') { throw $script:PnpErr }
    try {
        $l = @(Get-PnpDevice -PresentOnly -ErrorAction Stop)
    } catch {
        $script:PnpErr = 'Get-PnpDevice: ' + (Get-ErroTexto $_)
        throw $script:PnpErr
    }
    $script:PnpCache = $l
    return $l
}

# Win32_PnPSignedDriver (lento; uma vez so).
function Get-DriverMap {
    if ($null -ne $script:DriverMap) { return $script:DriverMap }
    if ($script:DriverMapErr -ne '') { throw $script:DriverMapErr }
    $map = @{}
    try {
        foreach ($d in @(Get-CimInstance -ClassName Win32_PnPSignedDriver -OperationTimeoutSec 90 -ErrorAction Stop)) {
            if ($null -ne $d.DeviceID -and ([string]$d.DeviceID) -ne '') { $map[[string]$d.DeviceID] = $d }
        }
    } catch {
        $script:DriverMapErr = 'Win32_PnPSignedDriver: ' + (Get-ErroTexto $_)
        throw $script:DriverMapErr
    }
    $script:DriverMap = $map
    return $map
}

function Get-DriverTexto {
    param([string]$InstanceId)
    $map = $null
    try { $map = Get-DriverMap } catch { return 'driver: indisponivel: ' + (Get-ErroTexto $_) }
    $d = $map[$InstanceId]
    if ($null -eq $d) { return 'driver: nao encontrado em Win32_PnPSignedDriver (sem driver instalado?)' }
    return ('driver: {0} | versao {1} | data {2} | INF {3} | assinado={4}' -f $d.DriverProviderName, $d.DriverVersion, (Format-Data $d.DriverDate), $d.InfName, $d.IsSigned)
}

function Get-PnpProp {
    param([string]$InstanceId, [string]$Chave)
    $p = Get-PnpDeviceProperty -InstanceId $InstanceId -KeyName $Chave -ErrorAction SilentlyContinue
    if ($null -eq $p) { return $null }
    return @($p)[0].Data
}

# Despeja as propriedades PnP (menos as que parecem numero de serie). Devolve o texto "LMP ..." se achar.
function Write-PropsPnp {
    param([string]$InstanceId, [int]$Max = 120)
    $props = @(Get-PnpDeviceProperty -InstanceId $InstanceId -ErrorAction Stop)
    $achado = ''
    $n = 0
    $omitidas = 0
    foreach ($p in ($props | Sort-Object { [string]$_.KeyName })) {
        $k = [string]$p.KeyName
        if ($k -match '(?i)serial|containerid|uniqueid') { continue }
        $v = Format-Dado $p.Data
        if ($v -eq '') { continue }
        if ($k -match '(?i)address|bdaddr') { $v = Hide-Bt12 $v }
        $v = Hide-Valor $v
        if ($v -match '\bLMP\b' -and $achado -eq '') { $achado = $v }
        if ($n -ge $Max) { $omitidas++; continue }
        Add-Linha ('    {0} = {1}' -f $k, $v)
        $n++
    }
    if ($omitidas -gt 0) { Add-Linha ('    ... ({0} propriedades omitidas)' -f $omitidas) }
    return $achado
}

# Recursos alocados (Win32_PnPAllocatedResource): faixas de memoria (BARs), IRQ, portas de E/S.
function Write-RecursosPnp {
    param([string]$InstanceId)
    $ents = @(Get-CimLista 'Win32_PnPEntity' | Where-Object { $_.DeviceID -eq $InstanceId })
    if ($ents.Count -eq 0) { Add-Linha '  recursos: dispositivo nao encontrado em Win32_PnPEntity'; return }
    $res = @(Get-CimAssociatedInstance -InputObject $ents[0] -Association Win32_PnPAllocatedResource -ErrorAction Stop)
    if ($res.Count -eq 0) {
        Add-Linha '  recursos: nenhum alocado (dispositivo parado/sem driver, ou o Windows nao expoe)'
        return
    }
    $mem = @()
    $irq = @()
    $io = @()
    $outros = @()
    foreach ($r in $res) {
        $cn = [string]$r.CimClass.CimClassName
        if ($cn -eq 'Win32_DeviceMemoryAddress') { $mem += $r }
        elseif ($cn -eq 'Win32_IRQResource') { $irq += $r }
        elseif ($cn -eq 'Win32_PortResource') { $io += $r }
        else { $outros += $cn }
    }
    foreach ($m in ($mem | Sort-Object { [uint64]$_.StartingAddress })) {
        $ini = [uint64]$m.StartingAddress
        $fim = [uint64]$m.EndingAddress
        $tam = $fim - $ini + 1
        Add-Linha ('  memoria : 0x{0:X8} - 0x{1:X8} (tamanho 0x{2:X} = {3} KiB)' -f $ini, $fim, $tam, ($tam / 1KB))
    }
    foreach ($i in $irq) {
        $n = [int64][uint32]$i.IRQNumber
        $txt = [string]$n
        if ($n -gt 2147483647) { $txt = ([string]($n - 4294967296)) + ' (negativo = interrupcao MSI/MSI-X)' }
        Add-Linha ('  IRQ     : ' + $txt)
    }
    foreach ($p in $io) {
        Add-Linha ('  porta ES: 0x{0:X4} - 0x{1:X4}' -f ([uint64]$p.StartingAddress), ([uint64]$p.EndingAddress))
    }
    if ($outros.Count -gt 0) { Add-Linha ('  outros  : ' + (($outros | Select-Object -Unique) -join ', ')) }
    Add-Linha '  nota    : a ordem das faixas do Windows NAO e a ordem dos BARs; BAR0 = Region 0 do `lspci -vv` (coletor Linux).'
}

function Write-Servicos {
    param([string]$Nomes, [string]$Regex)
    $lista = @()
    if ($IncluirServicos.IsPresent) {
        $lista = @(Get-Service -ErrorAction Stop | Where-Object { $_.Name -match $Regex -or $_.DisplayName -match $Regex } | Sort-Object Name)
    } else {
        foreach ($n in ($Nomes -split ',')) {
            $s = Get-Service -Name $n.Trim() -ErrorAction SilentlyContinue
            if ($null -ne $s) { $lista += $s }
        }
    }
    if ($lista.Count -eq 0) { Add-Linha '  servicos: nenhum encontrado'; return }
    foreach ($s in $lista) {
        Add-Linha ('  servico : {0} | {1} | inicio={2} | {3}' -f $s.Name, $s.Status, $s.StartType, $s.DisplayName)
    }
}

# ---------------------------------------------------------------------------------------------
# Comandos externos (netsh / powercfg), SOMENTE LEITURA, com timeout
# ---------------------------------------------------------------------------------------------
function Get-EncOem {
    if ($null -ne $script:EncOem) { return $script:EncOem }
    $enc = $null
    try {
        $oem = [int](Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Control\Nls\CodePage' -Name OEMCP -ErrorAction Stop).OEMCP
        $enc = [System.Text.Encoding]::GetEncoding($oem)
    } catch {
        $enc = $null
    }
    if ($null -eq $enc) {
        try { $enc = [System.Text.Encoding]::GetEncoding([System.Globalization.CultureInfo]::CurrentCulture.TextInfo.OEMCodePage) } catch { $enc = $null }
    }
    if ($null -eq $enc) { $enc = [System.Text.Encoding]::Default }
    $script:EncOem = $enc
    return $enc
}

function Invoke-Nativo {
    param([string]$Exe, [string]$Argumentos, [int]$TimeoutSec = 25)
    if (@('netsh.exe', 'powercfg.exe') -notcontains $Exe) {
        throw ('programa nao permitido neste coletor: ' + $Exe)
    }
    if ($Argumentos -notmatch '^(wlan show |/query |/getactivescheme)') {
        throw ('argumento nao permitido (somente leitura): ' + $Exe + ' ' + $Argumentos)
    }
    if ($Argumentos -match '(?i)key\s*=') {
        throw 'argumento com key= recusado: este coletor nunca le senhas'
    }
    $caminho = Join-Path ([Environment]::GetFolderPath('System')) $Exe
    if (-not (Test-Path -LiteralPath $caminho)) { throw ($Exe + ' nao encontrado em System32') }
    $enc = Get-EncOem

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $caminho
    $psi.Arguments = $Argumentos
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = $enc
    $psi.StandardErrorEncoding = $enc

    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    $timedOut = $false
    $out = ''
    $err = ''
    $code = -1
    try {
        [void]$p.Start()
        try { $p.StandardInput.Close() } catch { }
        $tOut = $p.StandardOutput.ReadToEndAsync()
        $tErr = $p.StandardError.ReadToEndAsync()
        if (-not $p.WaitForExit($TimeoutSec * 1000)) {
            $timedOut = $true
            try { $p.Kill() } catch { }
        }
        [void]$tOut.Wait(5000)
        [void]$tErr.Wait(5000)
        if ($tOut.IsCompleted) { $out = [string]$tOut.Result }
        if ($tErr.IsCompleted) { $err = [string]$tErr.Result }
        if ($p.HasExited) { $code = $p.ExitCode }
    } finally {
        $p.Dispose()
    }
    return [pscustomobject]@{ ExitCode = $code; Out = $out; Err = $err; TimedOut = $timedOut }
}

# Escreve o texto (ja mascarado) recuado; ignora linhas em branco.
function Write-Bruto {
    param([string]$Texto, [string]$Recuo = '    ', [int]$MaxLinhas = 400)
    $t = Hide-NetshText $Texto
    $n = 0
    foreach ($ln in ($t -split '\r?\n')) {
        if ($ln.Trim() -eq '') { continue }
        if ($n -ge $MaxLinhas) { Add-Linha ($Recuo + '... (truncado)'); break }
        Add-Linha ($Recuo + $ln.TrimEnd())
        $n++
    }
}

# Roda o netsh/powercfg e despeja a saida (mascarada). O resultado fica em $script:UltimoNetsh.
function Write-ComandoBruto {
    param([string]$Exe, [string]$Argumentos, [int]$Timeout = 25)
    Add-Linha ('--- ' + $Exe.Replace('.exe', '') + ' ' + $Argumentos + ' ---')
    $script:UltimoNetsh = $null
    $r = Invoke-Nativo $Exe $Argumentos $Timeout
    $script:UltimoNetsh = $r
    if ($r.TimedOut) { Add-Linha ('    indisponivel: tempo esgotado (' + $Timeout + ' s)'); return }
    $txt = $r.Out
    if ([string]::IsNullOrWhiteSpace($txt)) { $txt = $r.Err }
    if ([string]::IsNullOrWhiteSpace($txt)) {
        Add-Linha ('    (sem saida; codigo de saida ' + $r.ExitCode + ')')
        return
    }
    Write-Bruto $txt
    if ($r.ExitCode -ne 0) {
        Add-Linha ('    (codigo de saida ' + $r.ExitCode + ': comando nao suportado neste Windows, servico parado ou permissao negada)')
    }
}

# ---------------------------------------------------------------------------------------------
# Analise da saida do netsh (por FORMA, nao por rotulo: o Windows em portugues traduz os rotulos)
# ---------------------------------------------------------------------------------------------
function ConvertFrom-NetshScan {
    param([string]$Texto)
    $redes = New-Object System.Collections.Generic.List[object]
    $atual = $null
    $bss = $null
    $ctx = ''
    $nCab = 0
    foreach ($ln in ($Texto -split '\r?\n')) {
        $m = [regex]::Match($ln, '^\s*SSID\s+\d+\s*:\s*(.*?)\s*$')
        if ($m.Success) {
            $atual = [pscustomobject]@{
                Nome  = $m.Groups[1].Value
                Tipo  = ''
                Auth  = ''
                Cifra = ''
                Bss   = (New-Object System.Collections.Generic.List[object])
            }
            $redes.Add($atual)
            $bss = $null
            $ctx = 'ssid'
            $nCab = 0
            continue
        }
        if ($null -eq $atual) { continue }
        $mb = [regex]::Match($ln, '^\s*BSSID\s+\d+\s*:\s*(.*?)\s*$')
        if ($mb.Success) {
            $bss = [pscustomobject]@{
                Mac   = $mb.Groups[1].Value
                Sinal = ''
                Radio = ''
                Canal = ''
                Banda = ''
                Taxas = (New-Object System.Collections.Generic.List[string])
            }
            $atual.Bss.Add($bss)
            $ctx = 'bss'
            continue
        }
        $ma = [regex]::Match($ln, '^\s*([^:]+?)\s*:\s*(.*?)\s*$')
        if (-not $ma.Success) { continue }
        $val = $ma.Groups[2].Value
        if ($ctx -eq 'ssid') {
            $nCab++
            if ($nCab -eq 1) { $atual.Tipo = $val }
            elseif ($nCab -eq 2) { $atual.Auth = $val }
            elseif ($nCab -eq 3) { $atual.Cifra = $val }
        } elseif ($ctx -eq 'bss' -and $null -ne $bss) {
            if ($val -match '^\d{1,3}\s*%$') { if ($bss.Sinal -eq '') { $bss.Sinal = $val } }
            elseif ($val -match '^802\.11') { if ($bss.Radio -eq '') { $bss.Radio = $val } }
            elseif ($val -match 'GHz') { if ($bss.Banda -eq '') { $bss.Banda = $val } }
            elseif ($val -match '^\d{1,3}$') { if ($bss.Canal -eq '') { $bss.Canal = $val } }
            elseif ($val -match '^[\d.,]+(\s+[\d.,]+)+$') { $bss.Taxas.Add($val) }
        }
    }
    return ,$redes
}

# Normaliza autenticacao/cifra (texto localizado) para um rotulo curto. HEURISTICA: conferir o bruto.
function Get-SegNorm {
    param([string]$Auth, [string]$Cifra)
    if ($Auth -match 'WPA3') { return 'WPA3-SAE' }
    if ($Auth -match 'WPA2') {
        if ($Auth -match '(?i)enterprise|empresa|corporat') { return 'WPA2-Enterprise' }
        return 'WPA2-PSK'
    }
    if ($Auth -match 'WPA') {
        if ($Auth -match '(?i)enterprise|empresa|corporat') { return 'WPA-Enterprise' }
        return 'WPA-PSK'
    }
    if ($Auth -match '(?i)OWE|enhanced') { return 'OWE' }
    if ($Auth -match '(?i)open|abert') {
        if ($Cifra -match '(?i)WEP') { return 'WEP' }
        return 'ABERTA'
    }
    if ($Auth -match '(?i)shared|compartilh') { return 'WEP' }
    return 'DESCONHECIDA'
}

function Get-BandaDoCanal {
    param([string]$Canal, [string]$BandaTxt)
    if ($BandaTxt -ne '') { return $BandaTxt }
    if ($Canal -match '^\d+$') {
        $c = [int]$Canal
        if ($c -ge 1 -and $c -le 14) { return '2.4 GHz (inferido do canal)' }
        if ($c -ge 32) { return '5/6 GHz (inferido do canal)' }
    }
    return ''
}

# Divide a saida de "netsh wlan show profile name=..." em secoes (titulo + linha de tracos).
function ConvertFrom-NetshPerfil {
    param([string]$Texto)
    $lin = @($Texto -split '\r?\n')
    $secoes = New-Object System.Collections.Generic.List[object]
    $cur = $null
    for ($i = 0; $i -lt $lin.Count; $i++) {
        if ($i -gt 0 -and $lin[$i] -match '^\s*-{5,}\s*$' -and $lin[$i - 1].Trim() -ne '') {
            $cur = New-Object System.Collections.Generic.List[string]
            $secoes.Add($cur)
            continue
        }
        if ($null -ne $cur) {
            $m = [regex]::Match($lin[$i], '^\s*[^:]+?\s*:\s*(.*?)\s*$')
            if ($m.Success) { $cur.Add($m.Groups[1].Value) }
        }
    }
    $r = [pscustomobject]@{ Ok = $false; Ssid = ''; Auth = ''; Cifra = ''; Auto = '?'; SegLinhas = '' }
    if ($secoes.Count -lt 3) { return $r }
    # secao 0 = informacoes do perfil; 1 = conectividade (2o item = SSID); 2 = seguranca
    $s0 = $secoes[0]
    $s1 = $secoes[1]
    $s2 = $secoes[2]
    $auto = '?'
    foreach ($v in $s0) {
        if ($v -match '(?i)autom') { $auto = 'sim' }
    }
    if ($auto -eq '?' -and $s0.Count -ge 1) { $auto = 'nao' }
    $r.Auto = $auto
    if ($s1.Count -ge 2) { $r.Ssid = ($s1[1]).Trim('"') }
    $r.SegLinhas = ($s2 -join ' | ')
    $n = $s2.Count
    if (($n % 2) -eq 1) { $n-- }
    $auths = New-Object System.Collections.Generic.List[string]
    $cifras = New-Object System.Collections.Generic.List[string]
    for ($j = 0; ($j + 1) -lt $n; $j += 2) {
        if (-not $auths.Contains($s2[$j])) { $auths.Add($s2[$j]) }
        if (-not $cifras.Contains($s2[$j + 1])) { $cifras.Add($s2[$j + 1]) }
    }
    $r.Auth = ($auths -join ' + ')
    $r.Cifra = ($cifras -join ' + ')
    $r.Ok = ($r.Auth -ne '')
    return $r
}

function Get-RadioTypes {
    param([string]$Texto)
    $tipos = New-Object System.Collections.Generic.List[string]
    foreach ($ln in ($Texto -split '\r?\n')) {
        $m = [regex]::Match($ln, '^\s*[^:]+:\s*((?:802\.11[a-z]+\s*)+)\s*$')
        if ($m.Success) { $tipos.Add($m.Groups[1].Value.Trim()); continue }
        $m2 = [regex]::Match($ln, '^\s+((?:802\.11[a-z]+\s*)+)\s*$')
        if ($m2.Success) { $tipos.Add($m2.Groups[1].Value.Trim()) }
    }
    return ($tipos -join ' ')
}

# Coleta previa do netsh: o Windows lista as redes primeiro, depois a interface, depois os perfis,
# para que "Rede-01.." siga a ordem da varredura em TODAS as secoes.
function Initialize-Wlan {
    $w = @{
        ScanBruto = ''; ScanErro = ''; ScanHora = ''; Redes = (New-Object System.Collections.Generic.List[object])
        InterfBruto = ''; Conectada = ''
        PerfisErro = ''; Perfis = (New-Object System.Collections.Generic.List[object]); PerfisTotal = 0
    }
    $script:W = $w
    try {
        $r = Invoke-Nativo 'netsh.exe' 'wlan show networks mode=bssid' 30
        $txt = $r.Out
        if ([string]::IsNullOrWhiteSpace($txt)) { $txt = $r.Err }
        $redes = ConvertFrom-NetshScan $r.Out
        if ($redes.Count -eq 0 -and -not $r.TimedOut) {
            Start-Sleep -Seconds 5
            $r = Invoke-Nativo 'netsh.exe' 'wlan show networks mode=bssid' 30
            $txt = $r.Out
            if ([string]::IsNullOrWhiteSpace($txt)) { $txt = $r.Err }
            $redes = ConvertFrom-NetshScan $r.Out
        }
        if ($r.TimedOut) { $w.ScanErro = 'tempo esgotado em netsh wlan show networks' }
        $w.ScanBruto = $txt
        $w.Redes = $redes
        $w.ScanHora = (Get-Date).ToString('HH:mm:ss', [System.Globalization.CultureInfo]::InvariantCulture)
        foreach ($n in $redes) { [void](Get-SsidAlias $n.Nome) }
    } catch {
        $w.ScanErro = Get-ErroTexto $_
    }
    try {
        $r = Invoke-Nativo 'netsh.exe' 'wlan show interfaces' 25
        $txt = $r.Out
        if ([string]::IsNullOrWhiteSpace($txt)) { $txt = $r.Err }
        $w.InterfBruto = $txt
        foreach ($ln in ($r.Out -split '\r?\n')) {
            $m = [regex]::Match($ln, '^\s*SSID\s*:\s*(.+?)\s*$')
            if ($m.Success) { $w.Conectada = $m.Groups[1].Value; [void](Get-SsidAlias $w.Conectada) }
        }
    } catch {
        $w.InterfBruto = ''
    }
    try {
        $r = Invoke-Nativo 'netsh.exe' 'wlan show profiles' 25
        $nomes = New-Object System.Collections.Generic.List[string]
        foreach ($ln in ($r.Out -split '\r?\n')) {
            $m = [regex]::Match($ln, '^\s+[^:]+:\s*(\S.*?)\s*$')
            if ($m.Success) { $nomes.Add($m.Groups[1].Value) }
        }
        $w.PerfisTotal = $nomes.Count
        $max = [math]::Min($nomes.Count, 60)
        for ($i = 0; $i -lt $max; $i++) {
            $nome = $nomes[$i]
            $item = [pscustomobject]@{ Perfil = $nome; Ssid = ''; Auth = ''; Cifra = ''; Auto = '?'; Ok = $false; SegLinhas = ''; Erro = '' }
            if ($nome.Contains('"')) {
                $item.Erro = 'nome com aspas: detalhes nao consultados'
            } else {
                try {
                    $rp = Invoke-Nativo 'netsh.exe' ('wlan show profile name="' + $nome + '"') 20
                    $pp = ConvertFrom-NetshPerfil $rp.Out
                    $item.Ok = $pp.Ok
                    $item.Ssid = $pp.Ssid
                    $item.Auth = $pp.Auth
                    $item.Cifra = $pp.Cifra
                    $item.Auto = $pp.Auto
                    $item.SegLinhas = $pp.SegLinhas
                } catch {
                    $item.Erro = Get-ErroTexto $_
                }
            }
            $alias = $null
            if ($item.Ssid -ne '') { $alias = Get-SsidAlias $item.Ssid } else { $alias = Get-SsidAlias $nome }
            if ($script:Mask -and -not $script:SsidMap.ContainsKey($nome)) { $script:SsidMap[$nome] = $alias }
            $w.Perfis.Add($item)
        }
    } catch {
        $w.PerfisErro = Get-ErroTexto $_
    }
}

# ---------------------------------------------------------------------------------------------
# SECAO 1: SISTEMA
# ---------------------------------------------------------------------------------------------
function Write-SecaoSistema {
    Invoke-Parte 'Modelo' {
        $cs = (Get-CimLista 'Win32_ComputerSystem')[0]
        Add-Campo 'Fabricante' $cs.Manufacturer
        Add-Campo 'Modelo' $cs.Model
        Add-Campo 'SKU' $cs.SystemSKUNumber
        $script:ModeloTxt = ([string]$cs.Manufacturer + ' ' + [string]$cs.Model)
        if (-not $script:Mask) { Add-Campo 'Computador' $env:COMPUTERNAME }
        Add-Chave 'MODELO' (([string]$cs.Manufacturer + ' ' + [string]$cs.Model).Trim())
    }
    Invoke-Parte 'BIOS' {
        $b = (Get-CimLista 'Win32_BIOS')[0]
        Add-Campo 'BIOS' ('{0} {1}' -f $b.Manufacturer, $b.SMBIOSBIOSVersion)
        Add-Campo 'BIOS data' (Format-Data $b.ReleaseDate)
        Add-Chave 'BIOS' (([string]$b.SMBIOSBIOSVersion).Trim())
    }
    Invoke-Parte 'CPU' {
        foreach ($c in (Get-CimLista 'Win32_Processor')) {
            Add-Campo 'CPU' (([string]$c.Name) -replace '\s+', ' ')
            Add-Campo 'CPU nucleos' ('{0} nucleos / {1} threads / {2} MHz max' -f $c.NumberOfCores, $c.NumberOfLogicalProcessors, $c.MaxClockSpeed)
        }
    }
    Invoke-Parte 'RAM' {
        $cs = (Get-CimLista 'Win32_ComputerSystem')[0]
        Add-Campo 'RAM total' ('{0} GB utilizaveis' -f (Format-Num ($cs.TotalPhysicalMemory / 1GB) '0.0'))
        foreach ($m in (Get-CimLista 'Win32_PhysicalMemory')) {
            Add-Campo 'RAM modulo' ('{0} GB | {1} MHz | {2}' -f (Format-Num ($m.Capacity / 1GB) '0'), $m.Speed, ([string]$m.Manufacturer).Trim())
        }
    }
    Invoke-Parte 'Disco' {
        foreach ($dk in @(Get-Disk -ErrorAction Stop)) {
            Add-Campo ('Disco ' + $dk.Number) ('{0} | {1} GB | {2} | {3} | {4}' -f ([string]$dk.FriendlyName).Trim(), (Format-Num ($dk.Size / 1GB) '0.0'), $dk.PartitionStyle, $dk.BusType, $dk.HealthStatus)
        }
    }
    Invoke-Parte 'Tipo de disco' {
        foreach ($pd in @(Get-PhysicalDisk -ErrorAction Stop)) {
            Add-Campo 'Disco fisico' ('{0} | {1} | {2} GB' -f ([string]$pd.FriendlyName).Trim(), $pd.MediaType, (Format-Num ($pd.Size / 1GB) '0.0'))
        }
    }
    Invoke-Parte 'Bateria' {
        $bats = @(Get-CimLista 'Win32_Battery')
        if ($bats.Count -eq 0) { Add-Campo 'Bateria' 'nenhuma detectada (Win32_Battery vazio)'; return }
        $st = @{ 1 = 'descarregando'; 2 = 'na tomada (AC)'; 3 = 'carga completa'; 4 = 'baixa'; 5 = 'critica'; 6 = 'carregando'; 7 = 'carregando (alta)'; 8 = 'carregando (baixa)'; 9 = 'carregando (critica)'; 10 = 'indefinido'; 11 = 'parcialmente carregada' }
        foreach ($b in $bats) {
            $txt = [string]$st[[int]$b.BatteryStatus]
            if ($txt -eq '') { $txt = 'codigo ' + [string]$b.BatteryStatus }
            Add-Campo 'Bateria' ('{0} | carga {1}% | {2} | projeto {3} mV' -f ([string]$b.Name).Trim(), $b.EstimatedChargeRemaining, $txt, $b.DesignVoltage)
        }
        try {
            $full = (Get-CimLista 'BatteryFullChargedCapacity' 'root\wmi')[0]
            $stat = (Get-CimLista 'BatteryStaticData' 'root\wmi')[0]
            Add-Campo 'Bateria cap.' ('projeto {0} mWh | carga cheia atual {1} mWh' -f $stat.DesignedCapacity, $full.FullChargedCapacity)
        } catch {
            Add-Campo 'Bateria cap.' ('indisponivel: ' + (Get-ErroTexto $_))
        }
    }
    Invoke-Parte 'Windows' {
        $os = (Get-CimLista 'Win32_OperatingSystem')[0]
        $ver = ''
        try { $ver = [string](Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' -Name DisplayVersion -ErrorAction Stop).DisplayVersion } catch { $ver = '' }
        Add-Campo 'Windows' ('{0} | versao {1} | build {2} | {3} {4}' -f ([string]$os.Caption).Trim(), $os.Version, $os.BuildNumber, $os.OSArchitecture, $ver)
    }
    Invoke-Parte 'Firmware / Secure Boot' {
        $fw = $null
        try { $fw = [int](Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name PEFirmwareType -ErrorAction Stop).PEFirmwareType } catch { $fw = $null }
        if ($fw -eq 2) { Add-Campo 'Firmware' 'UEFI' }
        elseif ($fw -eq 1) { Add-Campo 'Firmware' 'BIOS legado (CSM)' }
        else { Add-Campo 'Firmware' 'indisponivel (PEFirmwareType ausente)' }
        $sb = $null
        $via = ''
        $motivo = ''
        try {
            $sb = [bool](Confirm-SecureBootUEFI -ErrorAction Stop)
            $via = 'Confirm-SecureBootUEFI'
        } catch {
            $motivo = Get-ErroTexto $_
        }
        if ($null -eq $sb) {
            try {
                $v = [int](Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State' -Name UEFISecureBootEnabled -ErrorAction Stop).UEFISecureBootEnabled
                $sb = ($v -eq 1)
                $via = 'registro SecureBoot\State'
            } catch { }
        }
        if ($null -eq $sb) {
            Add-Campo 'Secure Boot' ('indisponivel: ' + $motivo)
        } else {
            $txt = 'desativado'
            if ($sb) { $txt = 'ATIVADO' }
            Add-Campo 'Secure Boot' ('{0} (via {1})' -f $txt, $via)
        }
    }
}

# ---------------------------------------------------------------------------------------------
# SECAO 2: USB
# ---------------------------------------------------------------------------------------------
function Write-SecaoUsb {
    $pnp = @(Get-PnpPresentes)
    $usb = @($pnp | Where-Object { ([string]$_.InstanceId) -like 'USB\*' })
    $vids = @('0CF3', '0489', '04CA', '13D3', '0A5C', '8087')
    Add-Linha ('Dispositivos USB presentes (InstanceId iniciando em USB\): {0}' -f $usb.Count)
    Add-Linha 'Legenda: [BT] = classe Bluetooth | [VID] = VID de combo Wi-Fi/Bluetooth comum: 0CF3 Qualcomm Atheros, 0489 Foxconn,'
    Add-Linha '         04CA Lite-On, 13D3 IMC, 0A5C Broadcom, 8087 Intel (8087 tambem e o hub interno da Intel: NAO implica Bluetooth).'
    if ($script:Mask) { Add-Linha 'Mascara: o ultimo trecho do InstanceId (pode ser o numero de serie) foi omitido.' }
    Add-Linha ''

    $destaques = New-Object System.Collections.Generic.List[object]
    foreach ($d in ($usb | Sort-Object { [string]$_.InstanceId })) {
        $id = [string]$d.InstanceId
        $vp = Get-VidPid $id
        $cls = [string]$d.Class
        $marca = ''
        if ($cls -eq 'Bluetooth') { $marca = $marca + '[BT]' }
        if ($null -ne $vp -and ($vids -contains $vp.Vid) -and $cls -ne 'USB') { $marca = $marca + '[VID]' }
        if ($marca -ne '') {
            $destaques.Add([pscustomobject]@{ D = $d; Vp = $vp; Marca = $marca })
        }
    }

    Add-Linha '--- DESTAQUES (classe Bluetooth ou VID de combo) ---'
    if ($destaques.Count -eq 0) {
        Add-Linha '  (nenhum dispositivo USB com classe Bluetooth nem VID 0CF3/0489/04CA/13D3/0A5C/8087 fora da classe USB)'
        Add-Linha '  Se o Bluetooth do Inspiron nao aparece aqui: pode estar desligado (Fn+F2 / modo aviao / BIOS) ou sem driver.'
    }
    foreach ($x in $destaques) {
        $id = [string]$x.D.InstanceId
        Add-Linha ('{0,-10} {1}' -f $x.Marca, (Format-UsbId $id))
        Add-Linha ('           classe={0} | nome={1} | status={2}' -f $x.D.Class, ([string]$x.D.FriendlyName).Trim(), $x.D.Status)
        Add-Linha ('           ' + (Get-DriverTexto $id))
        if ($null -ne $x.Vp) {
            $vn = Get-NomeVendor $x.Vp.Vid
            if ($vn -ne '') { Add-Linha ('           fabricante do VID: ' + $vn) }
        }
    }
    Add-Linha ''
    Add-Linha '--- TODOS os dispositivos USB presentes ---'
    foreach ($d in ($usb | Sort-Object { [string]$_.InstanceId })) {
        $id = [string]$d.InstanceId
        Add-Linha ('{0} | classe={1} | {2} | status={3}' -f (Format-UsbId $id), $d.Class, ([string]$d.FriendlyName).Trim(), $d.Status)
        if (([string]$d.Status) -ne 'OK') {
            Add-Linha ('    ' + (Get-DriverTexto $id))
        }
    }

    # chaves para o GiraOS: radios Bluetooth (classe Bluetooth) e candidatos por VID
    $vistos = New-Object System.Collections.Generic.HashSet[string]
    $iBt = 0
    foreach ($x in $destaques) {
        if ($null -eq $x.Vp) { continue }
        $par = 'VID_' + $x.Vp.Vid + '&PID_' + $x.Vp.ProdId
        if (-not $vistos.Add($par)) { continue }
        if ($x.Marca -like '*[[]BT[]]*') {
            $iBt++
            $suf = ''
            if ($iBt -gt 1) { $suf = '_' + $iBt }
            Add-Chave ('BT_USB' + $suf) $par
            Add-Chave ('BT_USB_ID' + $suf) ($x.Vp.Vid + ':' + $x.Vp.ProdId)
        }
    }
    $iCand = 0
    foreach ($x in $destaques) {
        if ($null -eq $x.Vp) { continue }
        if ($x.Marca -like '*[[]BT[]]*') { continue }
        $par = 'VID_' + $x.Vp.Vid + '&PID_' + $x.Vp.ProdId
        if (-not $vistos.Add($par)) { continue }
        $iCand++
        Add-Chave ('BT_USB_CANDIDATO_' + $iCand) ($par + ' (classe ' + [string]$x.D.Class + '; VID de combo, NAO confirmado como Bluetooth)')
    }
}

# ---------------------------------------------------------------------------------------------
# SECAO 3: BLUETOOTH
# ---------------------------------------------------------------------------------------------
function Write-SecaoBluetooth {
    $pnp = @(Get-PnpPresentes)
    $bt = @($pnp | Where-Object { ([string]$_.Class) -eq 'Bluetooth' })
    $radios = @($bt | Where-Object { ([string]$_.InstanceId) -match '^(USB|PCI|ACPI|SDIO|UART)\\' })
    $enums = @($bt | Where-Object { ([string]$_.InstanceId) -match '^BTH\\' })
    $remotos = @($bt | Where-Object { ([string]$_.InstanceId) -match '^BTHENUM\\DEV_|^BTHLEDEVICE\\' })
    Add-Linha ('Dispositivos de classe Bluetooth presentes: {0} (radios: {1}, enumeradores: {2}, dispositivos remotos/pareados: {3})' -f $bt.Count, $radios.Count, $enums.Count, $remotos.Count)
    if ($radios.Count -eq 0) {
        Add-Linha 'NENHUM radio Bluetooth (classe Bluetooth em USB/PCI/ACPI) presente. Possiveis causas: radio desligado (Fn+F2, modo aviao,'
        Add-Linha 'BIOS), driver nao instalado (veja a secao USB: o dispositivo pode estar em outra classe, com status de erro) ou sem hardware.'
    }
    foreach ($r in $radios) {
        $id = [string]$r.InstanceId
        Add-Linha ''
        Add-Linha ('Radio: ' + ([string]$r.FriendlyName).Trim())
        Add-Linha ('  InstanceId: ' + (Format-UsbId $id))
        Add-Linha ('  status={0}' -f $r.Status)
        Add-Linha ('  ' + (Get-DriverTexto $id))
        $vp = Get-VidPid $id
        if ($null -ne $vp) { Add-Linha ('  USB VID:PID = {0}:{1}' -f $vp.Vid, $vp.ProdId) }
        $lmp = ''
        Invoke-Parte 'propriedades PnP do radio' {
            Add-Linha '  propriedades PnP (sem numeros de serie; MAC/BD_ADDR mascarados):'
            $script:LmpTmp = Write-PropsPnp $id 150
        }
        $lmp = [string]$script:LmpTmp
        $script:LmpTmp = ''
        if ($lmp -ne '') {
            Add-Linha ('  LMP/firmware encontrado nas propriedades: ' + $lmp)
            Add-Chave 'BT_LMP' $lmp
        } else {
            Add-Linha '  LMP/HCI: NAO exposto pelo PowerShell sem P/Invoke (este coletor nao compila codigo). Veja no Windows:'
            Add-Linha '           Gerenciador de Dispositivos > Bluetooth > radio > Propriedades > Avancado ("Firmware Version: LMP x.y")'
            Add-Linha '           ou rode o coletor Linux (hciconfig -a / btmgmt info) que informa HCI/LMP version e fabricante.'
        }
        Invoke-Parte 'energia do radio' {
            $inst = $id + '_0'
            $e = @(Get-CimLista 'MSPower_DeviceEnable' 'root\wmi' | Where-Object { ([string]$_.InstanceName) -eq $inst })
            if ($e.Count -gt 0) { Add-Linha ('  Windows pode desligar o radio para economizar energia: ' + [string]$e[0].Enable) }
        }
    }
    if ($enums.Count -gt 0) {
        Add-Linha ''
        Add-Linha 'Enumeradores:'
        foreach ($e in $enums) { Add-Linha ('  ' + ([string]$e.FriendlyName).Trim() + ' | status=' + [string]$e.Status) }
    }
    if ($remotos.Count -gt 0) {
        Add-Linha ''
        if ($script:Mask) {
            Add-Linha 'Dispositivos remotos conhecidos pelo Windows (nomes e enderecos MASCARADOS):'
        } else {
            Add-Linha 'Dispositivos remotos conhecidos pelo Windows:'
        }
        $i = 0
        foreach ($e in ($remotos | Sort-Object { [string]$_.FriendlyName })) {
            $i++
            $nome = ([string]$e.FriendlyName).Trim()
            if ($script:Mask) { $nome = ('Dispositivo-BT-{0:D2}' -f $i) }
            Add-Linha ('  {0} | status={1}' -f $nome, $e.Status)
        }
    }
    Add-Linha ''
    Invoke-Parte 'servicos Bluetooth' {
        Write-Servicos 'bthserv' '(?i)bluetooth|bth'
    }
}

# ---------------------------------------------------------------------------------------------
# SECAO 4: WI-FI
# ---------------------------------------------------------------------------------------------
function Get-AdaptadoresFisicos {
    $lista = New-Object System.Collections.Generic.List[object]
    $ok = $false
    try {
        foreach ($a in @(Get-NetAdapter -Physical -ErrorAction Stop)) {
            $lista.Add([pscustomobject]@{
                Nome = [string]$a.Name; Descricao = [string]$a.InterfaceDescription; Status = [string]$a.Status
                Velocidade = [string]$a.LinkSpeed; Mac = [string]$a.MacAddress; PnpId = [string]$a.PnPDeviceID
                Midia = [string]$a.PhysicalMediaType
            })
        }
        $ok = $true
    } catch {
        $ok = $false
    }
    if (-not $ok) {
        foreach ($a in (Get-CimLista 'Win32_NetworkAdapter' | Where-Object { $_.PhysicalAdapter -eq $true })) {
            $lista.Add([pscustomobject]@{
                Nome = [string]$a.NetConnectionID; Descricao = [string]$a.Name; Status = [string]$a.NetConnectionStatus
                Velocidade = [string]$a.Speed; Mac = [string]$a.MACAddress; PnpId = [string]$a.PNPDeviceID
                Midia = [string]$a.AdapterType
            })
        }
    }
    return ,$lista
}

function Write-SecaoWifi {
    $pnp = @(Get-PnpPresentes)
    $adap = $null
    try { $adap = Get-AdaptadoresFisicos } catch { $adap = New-Object System.Collections.Generic.List[object] }
    $wifi = @($adap | Where-Object { $_.Midia -match '802\.11|Wireless' -or $_.Descricao -match '(?i)wireless|wi-?fi|802\.11|wlan|atheros|QCA' })
    Add-Linha ('Adaptadores Wi-Fi (rede): {0}' -f $wifi.Count)
    $wid = ''
    foreach ($a in $wifi) {
        Add-Linha ('  Nome: {0} | {1} | status={2} | velocidade={3} | midia={4}' -f $a.Nome, $a.Descricao, $a.Status, $a.Velocidade, $a.Midia)
        Add-Linha ('  MAC : ' + (Hide-Mac $a.Mac))
        Add-Linha ('  PnP : ' + $a.PnpId)
        if ($wid -eq '' -and $a.PnpId -ne '') { $wid = $a.PnpId }
        $oui = ([regex]::Match(($a.Mac -replace '-', ':'), '^([0-9A-Fa-f]{2}:[0-9A-Fa-f]{2}:[0-9A-Fa-f]{2})')).Groups[1].Value
        if ($oui -ne '' ) { Add-Chave 'WIFI_MAC_OUI' $oui.ToUpperInvariant() }
    }
    # fallback: dispositivo PCI Qualcomm Atheros de classe Net (ou qualquer VEN_168C) mesmo sem driver de rede
    if ($wid -eq '') {
        $c = @($pnp | Where-Object { ([string]$_.InstanceId) -match '^PCI\\VEN_168C&' } | Select-Object -First 1)
        if ($c.Count -gt 0) {
            $wid = [string]$c[0].InstanceId
            Add-Linha ('  (sem adaptador de rede no Windows; achado por PCI VEN_168C: {0}, classe={1}, status={2})' -f $wid, $c[0].Class, $c[0].Status)
        }
    }
    if ($wid -eq '') {
        Add-Linha 'Nenhum adaptador Wi-Fi nem dispositivo PCI VEN_168C (Qualcomm Atheros) presente.'
        Add-Linha 'Hipoteses: radio desligado por chave/Fn+F2/modo aviao (nao aparece como "presente"), driver ausente, ou outra maquina.'
    } else {
        Add-Linha ''
        Add-Linha ('PNPDeviceID completo: ' + $wid)
        $pci = Get-PciIds $wid
        if ($null -ne $pci) {
            Add-Chave 'WIFI_PCI' $pci.Texto
            Add-Chave 'WIFI_PCI_PNPID' $wid
            Add-Linha ('  PCI: vendor {0} ({1}) | device {2} | revisao {3}' -f $pci.Ven, (Get-NomeVendor $pci.Ven), $pci.Dev, $pci.Rev)
            if ($pci.Subsys.Length -eq 8) {
                Add-Linha ('  SUBSYS {0}: subsystem vendor {1} ({2}) | subsystem device {3}' -f $pci.Subsys, $pci.Subsys.Substring(4, 4), (Get-NomeVendor $pci.Subsys.Substring(4, 4)), $pci.Subsys.Substring(0, 4))
            }
        }
        Invoke-Parte 'driver do Wi-Fi' {
            $dt = Get-DriverTexto $wid
            Add-Linha ('  ' + $dt)
            Add-Chave 'WIFI_DRIVER' ($dt -replace '^driver:\s*', '')
        }
        Invoke-Parte 'IDs de hardware' {
            $hw = Get-PnpProp $wid 'DEVPKEY_Device_HardwareIds'
            if ($null -ne $hw) { Add-Linha ('  HardwareIds: ' + (Format-Dado $hw)) }
            $loc = Get-PnpProp $wid 'DEVPKEY_Device_LocationInfo'
            if ($null -ne $loc) {
                Add-Linha ('  Localizacao: ' + (Format-Dado $loc))
                $mb = [regex]::Match([string]$loc, '(?i)bus\s+(\d+).*?(?:device|dispositivo)\s+(\d+).*?(?:function|funcao|fun..o)\s+(\d+)')
                if ($mb.Success) {
                    $bdf = '{0:X2}:{1:X2}.{2}' -f [int]$mb.Groups[1].Value, [int]$mb.Groups[2].Value, [int]$mb.Groups[3].Value
                    Add-Linha ('  BDF (comparar com o lspci do Linux): ' + $bdf)
                    Add-Chave 'WIFI_BDF' $bdf
                }
            }
            $par = Get-PnpProp $wid 'DEVPKEY_Device_Parent'
            if ($null -ne $par) {
                Add-Linha ('  Dispositivo pai (Root Port): ' + (Hide-Valor (Format-Dado $par)))
                Add-Chave 'WIFI_PAI' (Format-Dado $par)
            }
        }
        Invoke-Parte 'recursos alocados' {
            Add-Linha '  Recursos alocados (Win32_PnPAllocatedResource):'
            Write-RecursosPnp $wid
        }
        Invoke-Parte 'energia do Wi-Fi' {
            $inst = $wid + '_0'
            $e = @(Get-CimLista 'MSPower_DeviceEnable' 'root\wmi' | Where-Object { ([string]$_.InstanceName) -eq $inst })
            if ($e.Count -gt 0) { Add-Linha ('  Windows pode desligar o adaptador para economizar energia: ' + [string]$e[0].Enable) }
        }
        Invoke-Parte 'propriedades PnP do Wi-Fi' {
            Add-Linha '  propriedades PnP (sem numeros de serie; inclui, se existirem, DEVPKEY_PciDevice_* de link/ASPM):'
            [void](Write-PropsPnp $wid 150)
        }
        # recursos: faixa de memoria como chave
        Invoke-Parte 'chave de memoria' {
            $ents = @(Get-CimLista 'Win32_PnPEntity' | Where-Object { $_.DeviceID -eq $wid })
            if ($ents.Count -gt 0) {
                $res = @(Get-CimAssociatedInstance -InputObject $ents[0] -Association Win32_PnPAllocatedResource -ErrorAction Stop)
                $faixas = New-Object System.Collections.Generic.List[string]
                foreach ($r in $res) {
                    if ([string]$r.CimClass.CimClassName -eq 'Win32_DeviceMemoryAddress') {
                        $ini = [uint64]$r.StartingAddress
                        $fim = [uint64]$r.EndingAddress
                        $faixas.Add(('0x{0:X}+0x{1:X}' -f $ini, ($fim - $ini + 1)))
                    }
                }
                if ($faixas.Count -gt 0) { Add-Chave 'WIFI_FAIXAS_MEM' ($faixas -join ' ') }
                foreach ($r in $res) {
                    if ([string]$r.CimClass.CimClassName -eq 'Win32_IRQResource') {
                        $n = [int64][uint32]$r.IRQNumber
                        if ($n -gt 2147483647) { $n = $n - 4294967296 }
                        Add-Chave 'WIFI_IRQ' ([string]$n)
                    }
                }
            }
        }
    }
    Add-Linha ''
    Invoke-Parte 'netsh wlan show drivers' {
        Write-ComandoBruto 'netsh.exe' 'wlan show drivers' 25
        $r = $script:UltimoNetsh
        if ($null -ne $r -and -not $r.TimedOut) {
            $rt = Get-RadioTypes $r.Out
            if ($rt -ne '') {
                Add-Linha ('  >> tipos de radio suportados (extraido da saida; vale em qualquer idioma): ' + $rt)
                Add-Chave 'WIFI_RADIO_TYPES' $rt
                $bandas = New-Object System.Collections.Generic.List[string]
                if ($rt -match '802\.11[bgn]') { $bandas.Add('2,4 GHz (b/g/n)') }
                if ($rt -match '802\.11(a|ac|ax)(\s|$)') { $bandas.Add('5 GHz (a/ac/ax)') }
                if ($bandas.Count -eq 0) { $bandas.Add('indeterminado') }
                Add-Linha ('  >> bandas INFERIDAS dos tipos de radio (inferencia, nao medicao): ' + ($bandas -join ' + '))
            } else {
                Add-Linha '  >> tipos de radio nao encontrados na saida (WLAN AutoConfig parado ou sem driver WLAN).'
            }
            Add-Linha '  >> "Hosted network"/rede hospedada: ver a linha correspondente da saida acima (rotulo traduzido pelo Windows).'
        }
    }
    Invoke-Parte 'netsh wlan show interfaces' {
        Write-ComandoBruto 'netsh.exe' 'wlan show interfaces' 25
    }
    Invoke-Parte 'netsh wlan show wirelesscapabilities' {
        Write-ComandoBruto 'netsh.exe' 'wlan show wirelesscapabilities' 25
        $r = $script:UltimoNetsh
        if ($null -ne $r -and $r.ExitCode -ne 0) {
            Add-Linha '  (este comando so existe no Windows 10 1703+ e depende do driver)'
        }
    }
    Invoke-Parte 'servicos Wi-Fi' {
        Write-Servicos 'WlanSvc' '(?i)wlan|wifi|wi-fi|atheros|qualcomm|killer|dell|netprofm|nlasvc|wcmsvc'
    }
}

# ---------------------------------------------------------------------------------------------
# SECAO 5: GABARITO DE REDES
# ---------------------------------------------------------------------------------------------
function Write-SecaoGabarito {
    Add-Linha 'Fonte: netsh wlan show networks mode=bssid (varredura que o Windows ouviu; pode ser cache de ate ~1 min).'
    Add-Linha ('Hora da coleta: ' + [string]$script:W.ScanHora)
    if ($script:Mask) {
        Add-Linha 'Mascara: SSID -> Rede-NN (ordem da varredura); BSSID -> 3 primeiros octetos + XX:XX:XX. Seguranca/canal/sinal mantidos.'
    }
    Add-Linha 'Uso: compare com a lista do GiraOS (SSIDs/canais/seguranca coincidem?). O QCA9565 e 2,4 GHz: redes 5 GHz nao devem aparecer no GiraOS.'
    Add-Linha ''
    if ([string]$script:W.ScanErro -ne '') { throw ([string]$script:W.ScanErro) }
    $redes = $script:W.Redes
    $conectada = [string]$script:W.Conectada
    $salvos = New-Object 'System.Collections.Generic.HashSet[string]'
    foreach ($p in $script:W.Perfis) {
        if ($p.Ssid -ne '') { [void]$salvos.Add($p.Ssid) } else { [void]$salvos.Add($p.Perfil) }
    }
    $nBss = 0
    $canais = @{}
    $segs = @{}
    if ($redes.Count -eq 0) {
        Add-Linha 'Nenhuma rede listada pelo netsh. Causas comuns:'
        Add-Linha '  - radio Wi-Fi desligado (modo aviao, Fn+F2, chave) ou servico WLAN AutoConfig parado;'
        Add-Linha '  - Windows 11 24H2+/Windows 10 recente exige "Localizacao" ligada (Configuracoes > Privacidade) e/ou execucao como Administrador;'
        Add-Linha '  - sem driver WLAN (veja a secao WI-FI).'
        if (-not [string]::IsNullOrWhiteSpace([string]$script:W.ScanBruto)) {
            Add-Linha '  saida bruta do netsh (mascarada):'
            Write-Bruto ([string]$script:W.ScanBruto)
        }
    }
    $i = 0
    foreach ($n in $redes) {
        $i++
        $alias = Get-SsidAlias $n.Nome
        $seg = Get-SegNorm $n.Auth $n.Cifra
        $segs[$seg] = 1 + [int]$segs[$seg]
        $flags = ''
        if ($salvos.Contains($n.Nome)) { $flags = $flags + ' [salva]' }
        if ($conectada -ne '' -and $n.Nome -ceq $conectada) { $flags = $flags + ' [conectada]' }
        Add-Linha ('{0} | seg={1} | auth="{2}" | cifra="{3}" | tipo="{4}"{5}' -f $alias, $seg, $n.Auth, $n.Cifra, $n.Tipo, $flags)
        foreach ($b in $n.Bss) {
            $nBss++
            $banda = Get-BandaDoCanal $b.Canal $b.Banda
            $ch = [string]$b.Canal
            if ($ch -match '^\d+$') { $canais[$ch] = 1 + [int]$canais[$ch] }
            Add-Linha ('    BSSID {0} | sinal {1} | {2} | canal {3} | {4}' -f (Hide-Mac $b.Mac), $b.Sinal, $b.Radio, $b.Canal, $banda)
            if ($b.Taxas.Count -gt 0) { Add-Linha ('        taxas (Mbps): ' + ($b.Taxas -join ' / ')) }
        }
    }
    Add-Linha ''
    Add-Linha ('Resumo: {0} SSID(s), {1} BSSID(s).' -f $redes.Count, $nBss)
    $partesCanal = New-Object System.Collections.Generic.List[string]
    foreach ($k in ($canais.Keys | Sort-Object { [int]$_ })) { $partesCanal.Add(('{0}:{1}' -f $k, $canais[$k])) }
    $partesSeg = New-Object System.Collections.Generic.List[string]
    foreach ($k in ($segs.Keys | Sort-Object)) { $partesSeg.Add(('{0}:{1}' -f $k, $segs[$k])) }
    if ($partesCanal.Count -gt 0) { Add-Linha ('Canais em uso (canal:BSSIDs): ' + ($partesCanal -join ' ')) }
    if ($partesSeg.Count -gt 0) { Add-Linha ('Seguranca (rotulo normalizado por heuristica; conferir auth/cifra acima): ' + ($partesSeg -join ' ')) }
    Add-Chave 'GABARITO_REDES' ('{0} SSID / {1} BSSID (hora {2})' -f $redes.Count, $nBss, [string]$script:W.ScanHora)
    if ($partesCanal.Count -gt 0) { Add-Chave 'GABARITO_CANAIS' ($partesCanal -join ',') }
    if ($partesSeg.Count -gt 0) { Add-Chave 'GABARITO_SEGURANCA' ($partesSeg -join ',') }

    Add-Linha ''
    Add-Linha '--- REDES SALVAS (somente nome, autenticacao e cifra; SENHAS NUNCA SAO LIDAS) ---'
    if ([string]$script:W.PerfisErro -ne '') {
        Add-Linha ('indisponivel: ' + [string]$script:W.PerfisErro)
    } else {
        Add-Linha ('Perfis salvos: {0}{1}' -f $script:W.PerfisTotal, $(if ($script:W.PerfisTotal -gt 60) { ' (so os 60 primeiros detalhados)' } else { '' }))
        foreach ($p in $script:W.Perfis) {
            $nomeMostrar = $p.Perfil
            if ($p.Ssid -ne '') { $nomeMostrar = $p.Ssid }
            $alias = Get-SsidAlias $nomeMostrar
            $vista = 'nao'
            foreach ($n in $redes) { if ($n.Nome -ceq $nomeMostrar) { $vista = 'sim' } }
            if ($p.Erro -ne '') {
                Add-Linha ('{0} | indisponivel: {1}' -f $alias, $p.Erro)
            } elseif ($p.Ok) {
                Add-Linha ('{0} | auth="{1}" | cifra="{2}" | conectar-sozinho={3} | vista-na-varredura={4}' -f $alias, $p.Auth, $p.Cifra, $p.Auto, $vista)
            } else {
                Add-Linha ('{0} | auth/cifra nao extraidos (formato inesperado); linhas da secao de seguranca: {1}' -f $alias, $p.SegLinhas)
            }
        }
        Add-Chave 'REDES_SALVAS' ([string]$script:W.PerfisTotal)
    }
    if ([string]$script:W.InterfBruto -ne '' -and $conectada -ne '') {
        Add-Linha ''
        Add-Linha ('Rede conectada agora: ' + (Get-SsidAlias $conectada))
    }
    if ([string]$script:W.ScanBruto -ne '' -and $redes.Count -gt 0) {
        Add-Linha ''
        Add-Linha '--- saida bruta do netsh (mascarada), para conferir a analise acima ---'
        Write-Bruto ([string]$script:W.ScanBruto)
    }
}

# ---------------------------------------------------------------------------------------------
# SECAO 6: REDE (Ethernet, IP/DHCP)
# ---------------------------------------------------------------------------------------------
function Write-SecaoRede {
    $adap = Get-AdaptadoresFisicos
    Add-Linha ('Adaptadores fisicos: {0}' -f $adap.Count)
    foreach ($a in $adap) {
        Add-Linha ('  {0} | {1} | status={2} | velocidade={3} | midia={4}' -f $a.Nome, $a.Descricao, $a.Status, $a.Velocidade, $a.Midia)
        Add-Linha ('      MAC {0} | PnP {1}' -f (Hide-Mac $a.Mac), $a.PnpId)
        if ($a.PnpId -ne '') { Add-Linha ('      ' + (Get-DriverTexto $a.PnpId)) }
    }
    $pnp = @(Get-PnpPresentes)
    $eth = @($pnp | Where-Object { ([string]$_.InstanceId) -match '^PCI\\VEN_10EC&DEV_8136' } | Select-Object -First 1)
    Add-Linha ''
    if ($eth.Count -eq 0) {
        Add-Linha 'Ethernet RTL8136 (VEN_10EC&DEV_8136): NAO encontrada entre os PCI presentes.'
    } else {
        $eid = [string]$eth[0].InstanceId
        $pci = Get-PciIds $eid
        Add-Linha ('Ethernet RTL8136 (VEN_10EC&DEV_8136): presente | PNPDeviceID {0} | status={1}' -f $eid, $eth[0].Status)
        if ($null -ne $pci) { Add-Chave 'ETH_PCI' $pci.Texto }
        Add-Linha ('  ' + (Get-DriverTexto $eid))
        Invoke-Parte 'recursos da Ethernet' {
            Add-Linha '  Recursos alocados:'
            Write-RecursosPnp $eid
        }
    }
    Add-Linha ''
    Invoke-Parte 'IP/DHCP' {
        if ($script:Mask) { Add-Linha 'IP/DHCP atual (IPv4 mascarado como x.x.x.N; IPv6 e dominio DNS omitidos):' } else { Add-Linha 'IP/DHCP atual (IPv4):' }
        $cfgs = @(Get-CimLista 'Win32_NetworkAdapterConfiguration' | Where-Object { $_.IPEnabled -eq $true })
        if ($cfgs.Count -eq 0) { Add-Linha '  nenhuma interface com IP habilitado'; return }
        foreach ($c in $cfgs) {
            Add-Linha ('  ' + ([string]$c.Description).Trim())
            $v4 = New-Object System.Collections.Generic.List[string]
            foreach ($ip in @($c.IPAddress)) { if ([string]$ip -match '^\d{1,3}(\.\d{1,3}){3}$') { $v4.Add((Hide-Ip ([string]$ip))) } }
            $mask = ''
            if (@($c.IPSubnet).Count -gt 0) { $mask = [string]@($c.IPSubnet)[0] }
            Add-Linha ('      IPv4: {0} | mascara {1}' -f ($v4 -join ', '), $mask)
            $gw = New-Object System.Collections.Generic.List[string]
            foreach ($g in @($c.DefaultIPGateway)) { if ([string]$g -match '^\d{1,3}(\.\d{1,3}){3}$') { $gw.Add((Hide-Ip ([string]$g))) } }
            $dns = New-Object System.Collections.Generic.List[string]
            foreach ($d in @($c.DNSServerSearchOrder)) { if ([string]$d -match '^\d{1,3}(\.\d{1,3}){3}$') { $dns.Add((Hide-Ip ([string]$d))) } }
            Add-Linha ('      gateway: {0} | DNS: {1}' -f ($gw -join ', '), ($dns -join ', '))
            if ($c.DHCPEnabled) {
                $srv = ''
                if ($null -ne $c.DHCPServer) { $srv = Hide-Ip ([string]$c.DHCPServer) }
                $ob = ''
                $ex = ''
                if ($null -ne $c.DHCPLeaseObtained) { $ob = ([datetime]$c.DHCPLeaseObtained).ToString('yyyy-MM-dd HH:mm', [System.Globalization.CultureInfo]::InvariantCulture) }
                if ($null -ne $c.DHCPLeaseExpires) { $ex = ([datetime]$c.DHCPLeaseExpires).ToString('yyyy-MM-dd HH:mm', [System.Globalization.CultureInfo]::InvariantCulture) }
                Add-Linha ('      DHCP: ativo | servidor {0} | concessao {1} ate {2}' -f $srv, $ob, $ex)
            } else {
                Add-Linha '      DHCP: desativado (IP estatico)'
            }
        }
    }
}

# ---------------------------------------------------------------------------------------------
# SECAO 7: ENERGIA / ACPI
# ---------------------------------------------------------------------------------------------
function Write-SecaoEnergia {
    Invoke-Parte 'plano de energia' {
        $planos = @(Get-CimLista 'Win32_PowerPlan' 'root\cimv2\power' | Where-Object { $_.IsActive -eq $true })
        if ($planos.Count -gt 0) {
            Add-Campo 'Plano ativo' ([string]$planos[0].ElementName)
        } else {
            Write-ComandoBruto 'powercfg.exe' '/getactivescheme' 15
        }
    }
    Invoke-Parte 'ASPM (politica do plano)' {
        Add-Linha ''
        Add-Linha 'PCI Express > Gerenciamento de energia do estado de link (politica do PLANO; 0=Desligado 1=Moderado 2=Maximo):'
        Write-ComandoBruto 'powercfg.exe' '/query SCHEME_CURRENT SUB_PCIEXPRESS' 20
    }
    Add-Linha ''
    Add-Linha 'ASPM real do link do Wi-Fi (campo LnkCtl do PCIe): NAO DISPONIVEL no Windows via WMI/PowerShell.'
    Add-Linha '  So e legivel lendo o config space PCI. Use o coletor Linux (lspci -vvv: "LnkCtl: ASPM L0s L1 Enabled/Disabled")'
    Add-Linha '  e o relatorio "diagnostico" do proprio GiraOS (GiraOS-Logs\acpi\ guarda as tabelas ACPI: FADT/MCFG/DSDT).'
    Add-Linha '  As propriedades DEVPKEY_PciDevice_* (velocidade/largura do link) aparecem na secao WI-FI, se o Windows as expuser.'
}

# ---------------------------------------------------------------------------------------------
# CABECALHO e BLOCO FINAL
# ---------------------------------------------------------------------------------------------
function Write-Cabecalho {
    param([bool]$Admin)
    $agora = Get-Date
    Add-Linha 'GiraOS Elite - Inventario de Hardware (Windows) - coletor N3 Wi-Fi/Bluetooth'
    Add-Linha ('Gerado em       : {0} (local) / {1} (UTC)' -f $agora.ToString('yyyy-MM-dd HH:mm:ss', [System.Globalization.CultureInfo]::InvariantCulture), $agora.ToUniversalTime().ToString("yyyy-MM-dd'T'HH:mm:ss'Z'", [System.Globalization.CultureInfo]::InvariantCulture))
    Add-Linha ('Script          : Coletar-Hardware-GiraOS.ps1 versao {0}' -f $script:Versao)
    Add-Linha ('PowerShell      : {0} | processo 64-bit: {1} | SO 64-bit: {2}' -f $PSVersionTable.PSVersion, [Environment]::Is64BitProcess, [Environment]::Is64BitOperatingSystem)
    Add-Linha ('Administrador   : {0}' -f $(if ($Admin) { 'sim' } else { 'nao (algumas leituras podem falhar: Secure Boot, netsh wlan)' }))
    if ($script:Mask) {
        Add-Linha 'Mascara         : LIGADA (SSIDs/BSSIDs vizinhos, MACs, IPs, nome do computador/usuario e numeros de serie omitidos)'
    } else {
        Add-Linha 'Mascara         : DESLIGADA (-SemMascara): contem SSIDs/BSSIDs/MACs/IPs REAIS - nao publique este arquivo'
    }
    Add-Linha 'Modo            : SOMENTE LEITURA (nada foi alterado, instalado ou baixado)'
    Add-Linha 'VALIDACAO       : este script foi revisado estaticamente mas NAO foi executado por quem o escreveu (sem PowerShell no ambiente'
    Add-Linha '                  de desenvolvimento). Qualquer secao que falhar diz "indisponivel: motivo"; envie o arquivo mesmo assim.'
    Add-Linha 'Escopo          : FATOS lidos do Windows desta maquina. O que o Windows nao expoe aparece como "nao disponivel" (nao inventado).'
    Add-Linha ''
}

function Write-BlocoGiraos {
    Add-Titulo 'PARA O GIRAOS'
    Add-Linha '# Linhas-chave prontas para colar. Tudo abaixo e FATO lido desta maquina; NAO_ENCONTRADO = nao confirmado (nao e "ausente").'
    Add-Linha ('COLETOR=Coletar-Hardware-GiraOS.ps1 {0}' -f $script:Versao)
    Add-Linha ('MASCARA={0}' -f $(if ($script:Mask) { 'ligada' } else { 'desligada' }))
    foreach ($k in @('WIFI_PCI', 'BT_USB', 'ETH_PCI')) {
        if ($script:ChavesSet.Add($k)) { $script:Chaves.Add($k + '=NAO_ENCONTRADO') }
    }
    foreach ($linha in $script:Chaves) { Add-Linha $linha }
    Add-Linha '# Em BT_USB_CANDIDATO_n o VID e de combo Wi-Fi/Bluetooth conhecido mas a classe NAO e Bluetooth: confirmar no Linux (lsusb -v).'
    Add-Linha '# O firmware/MAC de fabrica do Wi-Fi e o SREV do chip NAO vem do Windows: use o coletor Linux (dmesg ath9k/ath3k).'
}

# =============================================================================================
# PRINCIPAL
# =============================================================================================
Write-Host 'GiraOS - Coletor de hardware (Windows) - SOMENTE LEITURA'
Write-Host ('Mascara de privacidade: ' + $(if ($script:Mask) { 'LIGADA' } else { 'DESLIGADA (-SemMascara)' }))
$admin = Test-Admin
if (-not $admin) { Write-Host 'Aviso: sem privilegio de Administrador; Secure Boot e a varredura de redes podem falhar.' -ForegroundColor Yellow }

Write-Cabecalho -Admin $admin

Write-Host 'Coletando redes Wi-Fi (netsh) ...'
try { Initialize-Wlan } catch { Write-Host ('Aviso: coleta previa do netsh falhou: ' + (Get-ErroTexto $_)) -ForegroundColor Yellow }

Invoke-Secao 'SISTEMA' { Write-SecaoSistema }
Invoke-Secao 'USB' { Write-SecaoUsb }
Invoke-Secao 'BLUETOOTH' { Write-SecaoBluetooth }
Invoke-Secao 'WI-FI' { Write-SecaoWifi }
Invoke-Secao 'GABARITO DE REDES (o que o Windows enxerga ao redor)' { Write-SecaoGabarito }
Invoke-Secao 'REDE (Ethernet RTL8136, IP/DHCP)' { Write-SecaoRede }
Invoke-Secao 'ENERGIA / ACPI' { Write-SecaoEnergia }

$script:SecaoN++
Write-Host ('[{0}/{1}] PARA O GIRAOS ...' -f $script:SecaoN, $script:SecaoTotal)
try { Write-BlocoGiraos } catch { Add-Linha ('indisponivel: ' + (Get-ErroTexto $_)) }

# ---- grava o relatorio ----
$texto = Hide-Final ($script:Sb.ToString())
$stamp = (Get-Date).ToString('yyyyMMdd-HHmmss', [System.Globalization.CultureInfo]::InvariantCulture)
$nomeArq = 'GiraOS-Inventario-' + $stamp + '.txt'
$pasta = $PastaSaida
if ([string]::IsNullOrWhiteSpace($pasta)) {
    if (-not [string]::IsNullOrEmpty($PSScriptRoot)) { $pasta = $PSScriptRoot } else { $pasta = (Get-Location).Path }
}
$caminhoFinal = ''
$erroGravar = ''
try {
    $pasta = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($pasta)
    if (-not (Test-Path -LiteralPath $pasta)) { New-Item -ItemType Directory -Path $pasta -Force | Out-Null }
    $caminhoFinal = Join-Path $pasta $nomeArq
    [System.IO.File]::WriteAllText($caminhoFinal, $texto, (New-Object System.Text.UTF8Encoding($true)))
} catch {
    $erroGravar = Get-ErroTexto $_
}

Write-Host ''
if ($erroGravar -ne '') {
    Write-Host ('ERRO: nao consegui gravar o relatorio: ' + $erroGravar) -ForegroundColor Red
    Write-Host 'Rode de uma pasta com escrita ou use -PastaSaida. Conteudo do relatorio abaixo (copie e cole):' -ForegroundColor Red
    Write-Host $texto
    exit 1
}
Write-Host ('Relatorio gravado em: ' + $caminhoFinal) -ForegroundColor Green
if ($script:Mask) {
    Write-Host 'O que foi MASCARADO / omitido:'
    Write-Host ('  - SSIDs de redes (vizinhas e salvas) -> Rede-NN : {0} nome(s) distinto(s)' -f $script:Cont['Ssid'])
    Write-Host ('  - BSSIDs/MACs -> 3 primeiros octetos + XX:XX:XX  : {0} ocorrencia(s)' -f $script:Cont['Mac'])
    Write-Host ('  - IPs IPv4 -> x.x.x.N (IPv6 omitido)             : {0} ocorrencia(s)' -f $script:Cont['Ip'])
    Write-Host ('  - ultimo trecho de InstanceId USB (serial)       : {0} ocorrencia(s)' -f $script:Cont['UsbSerial'])
    Write-Host ('  - enderecos Bluetooth (BD_ADDR)                  : {0} ocorrencia(s)' -f $script:Cont['BtAddr'])
    Write-Host ('  - nome do computador/usuario                     : {0} ocorrencia(s) substituida(s)' -f $script:Cont['Nome'])
    Write-Host '  - numeros de serie (BIOS/disco/RAM/bateria) NUNCA sao coletados; senhas de Wi-Fi NUNCA sao lidas.'
} else {
    Write-Host 'ATENCAO: -SemMascara - o arquivo contem SSIDs/BSSIDs/MACs/IPs reais. Nao publique; use so localmente.' -ForegroundColor Yellow
}
if ($script:Falhas.Count -gt 0) {
    Write-Host ('Partes que falharam ("indisponivel" no arquivo): ' + (($script:Falhas | Select-Object -Unique) -join '; ')) -ForegroundColor Yellow
}
Write-Host 'Lembrete: este script nao foi executado por quem o escreveu; se algo estiver estranho, envie o arquivo assim mesmo.'
exit 0

[CmdletBinding()]
param(
    [ValidateSet('Menu', 'Solo', 'Elite', 'Join', 'Host', 'Bot', 'Ghost', 'Server')]
    [string]$Mode = 'Menu',
    [string]$Server,
    [string]$PlayerName,
    [ValidatePattern('^[A-Za-z0-9_-]{1,32}$')]
    [string]$Session,
    [ValidateRange(1, 4)]
    [int]$GhostCount = 1,
    [string]$StatusPath,
    [ValidatePattern('^(original|[0-9A-Fa-f]{6})$')]
    [string]$OutfitColor,
    [ValidateRange(1, 5)]
    [int]$GameLanguage
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$interactive = $Mode -eq 'Menu'

if ($interactive) {
    Write-Host '1. Rejoindre'
    Write-Host '2. Heberger et jouer'
    Write-Host '3. Tester le bot'
    Write-Host '4. Rejouer ses mouvements avec le bot'
    Write-Host '5. Jouer en solo'
    Write-Host '6. Tester les fantomes elites en solo (x4)'
    $Mode = switch (Read-Host 'Mode') {
        '1' { 'Join' }
        '2' { 'Host' }
        '3' { 'Bot' }
        '4' { 'Ghost' }
        '5' { 'Solo' }
        '6' { 'Elite' }
        default { throw 'Choix invalide.' }
    }
}

if ($Mode -eq 'Join') {
    if (!$Server) {
        Write-Host 'Deux jeux sur le meme PC : saisis 127.0.0.1.'
        $Server = Read-Host "Adresse IPv4 de l'hote"
    }
    $address = $null
    if ($Server -notmatch '^(\d{1,3}\.){3}\d{1,3}$' -or
        ![Net.IPAddress]::TryParse($Server, [ref]$address) -or $address.ToString() -ne $Server) {
        throw 'Saisis une adresse IPv4 comme 192.168.1.20 ou 127.0.0.1.'
    }
}

if ($Mode -in 'Host', 'Join') {
    if (!$PlayerName -and $interactive) { $PlayerName = Read-Host 'Pseudo [Luigi]' }
    if (!$PlayerName) { $PlayerName = 'Luigi' }
    if ($PlayerName -notmatch '^[ -~]{1,16}$' -or !$PlayerName.Trim()) {
        throw 'Le pseudo doit contenir 1 a 16 caracteres ASCII imprimables.'
    }
    if ($Mode -eq 'Host' -and $interactive -and !$PSBoundParameters.ContainsKey('GhostCount')) {
        $choice = Read-Host 'Multiplicateur de petits fantomes [1]'
        if ($choice -and $choice -notmatch '^[1-4]$') { throw 'Choisis 1, 2, 3 ou 4.' }
        if ($choice) { $GhostCount = [int]$choice }
    }
}

if ($Mode -eq 'Join') {
    # Query before the game starts, so the first mansion layout uses the host's count.
    $client = [Net.Sockets.UdpClient]::new()
    try {
        $client.Connect($address, 27621)
        $client.Client.ReceiveTimeout = 700
        $nonce = [guid]::NewGuid().ToByteArray()
        [byte[]]$question = [Text.Encoding]::ASCII.GetBytes('LMQ1') + $nonce[0..7]
        $configured = $false
        for ($attempt = 0; $attempt -lt 6 -and !$configured; $attempt++) {
            try {
                [void]$client.Send($question, $question.Length)
                $sender = [Net.IPEndPoint]::new([Net.IPAddress]::Any, 0)
                $reply = $client.Receive([ref]$sender)
                if ($reply.Length -eq 13 -and [Text.Encoding]::ASCII.GetString($reply, 0, 4) -eq 'LMC1' -and
                    [BitConverter]::ToUInt64($reply, 4) -eq [BitConverter]::ToUInt64($question, 4) -and
                    $reply[12] -in 1, 2, 3, 4) {
                    $GhostCount = [int]$reply[12]
                    $configured = $true
                }
            } catch [Net.Sockets.SocketException] {
                Start-Sleep -Milliseconds 150
            }
        }
        if (!$configured) { throw 'Relais injoignable ou ancien. Verifie que ton hote a lance la meme version du mod.' }
    } finally { $client.Dispose() }
    Write-Host "Multiplicateur choisi par l'hote : x$GhostCount"
}

if ($Mode -in 'Host', 'Server') {
    if ($interactive -and !$PSBoundParameters.ContainsKey('Session')) {
        $Session = Read-Host 'Nom de la partie a sauvegarder ou reprendre [vide = temporaire]'
    }
    if ($Session) {
        if ($Session -notmatch '^[A-Za-z0-9_-]{1,32}$') {
            throw 'Le nom de partie doit contenir 1 a 32 lettres, chiffres, tirets ou underscores.'
        }
        $checkpoint = Join-Path $env:LOCALAPPDATA "LuigisMansion-Online\Sessions\$Session.sqlite3"
    }
}

if ($Mode -ne 'Server') {
    $gamePath = Join-Path $root 'LuigisMansionRecomp.exe'
    if (!(Test-Path -LiteralPath $gamePath -PathType Leaf)) {
        $gamePath = Join-Path $root 'build\windows-clang\LuigisMansionRecomp.exe'
    }
    if (!(Test-Path -LiteralPath $gamePath -PathType Leaf)) {
        throw "Jeu compile introuvable. Chemin attendu : $gamePath"
    }
}

if ($Mode -in 'Host', 'Bot', 'Ghost', 'Server') {
    $python = Get-Command python.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    $pythonPath = if ($python) { $python.Source }
    if (!$pythonPath) {
        $py = Get-Command py.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($py) {
            $pythonPath = & ($py.Source) -3 -c 'import sys; print(sys.executable)'
            if ($LASTEXITCODE) { $pythonPath = $null }
        }
    }
    if (!$pythonPath) { throw 'Python 3 est requis pour lancer le serveur.' }
    $serverScript = if ($Mode -in 'Host', 'Server') { 'online_relay.py' } else { 'online_fake_server.py' }
    $serverPath = Join-Path $PSScriptRoot $serverScript
    $serverArgs = '-u "' + $serverPath + '"'
    if ($Mode -eq 'Ghost') { $serverArgs += ' --ghost' }
    if ($Mode -eq 'Host') { $serverArgs += " --ghost-count $GhostCount" }
    if ($checkpoint) { $serverArgs += ' --checkpoint "' + $checkpoint + '"' }
}

if ($Mode -eq 'Server') {
    Write-Host 'Relais LAN sur le port UDP 27621. Ctrl+C pour arreter.'
    $relayArgs = @('-u', $serverPath, '--ghost-count', $GhostCount)
    if ($checkpoint) { $relayArgs += @('--checkpoint', $checkpoint) }
    & $pythonPath @relayArgs
    exit $LASTEXITCODE
}

$serverProcess = $null
$gameProcess = $null
try {
    if ($Mode -in 'Host', 'Bot', 'Ghost') {
        $serverStart = New-Object Diagnostics.ProcessStartInfo
        $serverStart.FileName = $pythonPath
        $serverStart.Arguments = $serverArgs
        $serverStart.WorkingDirectory = $root
        $serverStart.UseShellExecute = $false
        $serverStart.RedirectStandardOutput = $true
        $serverStart.RedirectStandardError = $true
        $serverStart.CreateNoWindow = $true
        $serverProcess = [Diagnostics.Process]::Start($serverStart)
        $ready = $serverProcess.StandardOutput.ReadLineAsync()
        $errors = $serverProcess.StandardError.ReadToEndAsync()
        if (!$ready.Wait(5000) -or !$ready.Result) {
            if ($serverProcess.HasExited) { Write-Host $errors.GetAwaiter().GetResult() }
            throw 'Le serveur a echoue au demarrage. Verifie que le port UDP 27621 est libre.'
        }
        Write-Host $ready.Result
        $nextLine = $serverProcess.StandardOutput.ReadLineAsync()
    }

    $gameStart = New-Object Diagnostics.ProcessStartInfo
    $gameStart.FileName = $gamePath
    $gameStart.WorkingDirectory = Split-Path -Parent $gamePath
    $gameStart.UseShellExecute = $false
    $gameEnv = $gameStart.EnvironmentVariables
    foreach ($key in 'LM_ONLINE_SERVER', 'LM_ONLINE_FAKE', 'LM_ONLINE_NAME', 'LM_SMALL_GHOST_COUNT', 'LM_SOLO_ELITE_TEST') {
        $gameEnv.Remove($key)
    }
    if ($OutfitColor) {
        $gameEnv['LM_HAT_COLOR'] = $OutfitColor
        $gameEnv['LM_SHIRT_COLOR'] = $OutfitColor
    }
    if ($GameLanguage) { $gameEnv['LM_PAL_LANGUAGE'] = [string]$GameLanguage }
    if ($Mode -in 'Host', 'Join') {
        $gameEnv['LM_ONLINE_SERVER'] = if ($Mode -eq 'Host') { '127.0.0.1' } else { $Server }
        $gameEnv['LM_ONLINE_NAME'] = $PlayerName
        $gameEnv['LM_SMALL_GHOST_COUNT'] = [string]$GhostCount
    }
    if ($Mode -in 'Bot', 'Ghost') { $gameEnv['LM_ONLINE_FAKE'] = '1' }
    if ($Mode -eq 'Elite') {
        $gameEnv['LM_SOLO_ELITE_TEST'] = '1'
        $gameEnv['LM_SMALL_GHOST_COUNT'] = if ($PSBoundParameters.ContainsKey('GhostCount')) { [string]$GhostCount } else { '4' }
    }

    if ($Mode -eq 'Elite' -or ($Mode -eq 'Join' -and [Net.IPAddress]::IsLoopback($address))) {
        $profileName = if ($Mode -eq 'Elite') { 'LuigisMansion-EliteTest' } else { 'LuigisMansion-Online-Player2' }
        $profile = Join-Path $env:LOCALAPPDATA $profileName
        $profileData = Join-Path $profile "Luigi's Mansion Recompiled"
        $mainData = Join-Path $env:APPDATA "Luigi's Mansion Recompiled"
        if ($env:LM_PORTABLE -eq '1' -or
            ($env:LM_PORTABLE -ne '0' -and ((Test-Path (Join-Path $gameStart.WorkingDirectory 'portable.txt')) -or
                                          (Test-Path (Join-Path $gameStart.WorkingDirectory 'portable'))))) {
            $mainData = Join-Path $gameStart.WorkingDirectory 'portable'
        }
        New-Item -ItemType Directory -Force -Path $profileData | Out-Null
        foreach ($name in 'install.ini', 'game') {
            $source = Join-Path $mainData $name
            $dest = Join-Path $profileData $name
            if ((Test-Path -LiteralPath $source) -and !(Test-Path -LiteralPath $dest)) {
                Copy-Item -LiteralPath $source -Destination $dest -Recurse
            }
        }
        $gameEnv['APPDATA'] = $profile
        $gameEnv['LM_PORTABLE'] = '0'
        $gameEnv.Remove('LM_CARD_DIR')
        Write-Host "Profil de jeu : $profileData"
    }

    $gameProcess = [Diagnostics.Process]::Start($gameStart)
    if ($StatusPath -and [IO.File]::Exists($StatusPath)) {
        [IO.File]::WriteAllText($StatusPath, 'started')
    }
    while (!$gameProcess.WaitForExit(250)) {
        while ($nextLine -and $nextLine.IsCompleted) {
            $line = $nextLine.GetAwaiter().GetResult()
            if ($null -eq $line) { $nextLine = $null }
            else {
                Write-Host $line
                $nextLine = $serverProcess.StandardOutput.ReadLineAsync()
            }
        }
        if ($serverProcess -and $serverProcess.HasExited) {
            Write-Warning 'Le serveur local est arrete.'
            break
        }
    }
    if (!$gameProcess.HasExited) { $gameProcess.WaitForExit() }
    exit $gameProcess.ExitCode
} finally {
    if ($serverProcess) {
        if (!$serverProcess.HasExited) {
            $serverProcess.Kill()
            $serverProcess.WaitForExit()
        }
        $serverProcess.Dispose()
    }
    if ($gameProcess) { $gameProcess.Dispose() }
}

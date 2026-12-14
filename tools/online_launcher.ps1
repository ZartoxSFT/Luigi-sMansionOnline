[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationFramework

$layout = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'online_launcher.xaml') -Raw -Encoding UTF8
$window = [Windows.Markup.XamlReader]::Parse($layout)
$ui = @{}
foreach ($name in 'Modes', 'HostMode', 'JoinMode', 'Fields', 'Nickname', 'NameError', 'HostFields',
                 'SessionName', 'SessionHelp', 'JoinFields', 'Address', 'AddressHelp',
                 'GhostCount', 'Play', 'Status', 'Solo', 'Pages', 'PlayTab', 'CharacterTab', 'SettingsTab',
                 'Tagline', 'PlayTitle', 'NickLabel', 'SessionLabel', 'AddressLabel', 'Options', 'GhostLabel', 'GhostHelp',
                 'CharacterTitle', 'OutfitTitle', 'OutfitHelp', 'ColorLabel', 'OutfitColor', 'ColorGame', 'ColorOriginal', 'ColorMint',
                 'ColorLavender', 'ColorBlue', 'ColorRed', 'ColorCustom', 'HexFields', 'HexLabel', 'CustomHex', 'HexError',
                 'HatPreview', 'ShirtPreview', 'SettingsTitle', 'UiLanguageLabel', 'UiLanguage',
                 'GameLanguageLabel', 'GameLanguage', 'GameDefault', 'GameLanguageHelp') {
    $ui[$name] = $window.FindName($name)
}

$state = @{ Process = $null; Path = $null; Started = $false }
$normal = [Windows.Media.Brushes]::LightGray
$errorBrush = [Windows.Media.BrushConverter]::new().ConvertFromString('#FFB5AE')
$copy = @{
    en = @{
        Tagline = 'Two-player co-op · Windows · PAL'; PlayTab = '_Play'; CharacterTab = '_Character'; SettingsTab = '_Settings'
        PlayTitle = 'Play online'; HostMode = 'Host'; JoinMode = 'Join'; NickLabel = '_Nickname'
        SessionLabel = '_Session name (optional)'; AddressLabel = '_Host IPv4 address'; Options = 'Session options'
        GhostLabel = '_Small ghosts'; Solo = 'Play solo'; GhostHelp = 'This multiplier applies to everyone in the session.'
        SessionHelp = 'Leave blank for a temporary session.'; AddressHelp = 'Use 127.0.0.1 to test on this PC.'
        CharacterTitle = 'Customize Luigi'; OutfitTitle = 'Cap and shirt'; OutfitHelp = 'Your partner sees the selected color too.'
        ColorLabel = '_Color'; ColorGame = 'Use game setting'; ColorOriginal = 'Original green'; ColorMint = 'Mint'; ColorLavender = 'Lavender'
        ColorBlue = 'Midnight blue'; ColorRed = 'Cherry red'; ColorCustom = 'Custom'; HexLabel = '_Hex code'
        SettingsTitle = 'Settings'; UiLanguageLabel = '_Launcher language'; GameLanguageLabel = '_Game language (PAL)'
        GameDefault = 'Use game setting'
        GameLanguageHelp = 'This choice applies to new PAL saves. For an existing save, change the language in the game options.'
    }
    fr = @{}
}
foreach ($key in $copy.en.Keys) {
    $control = $ui[$key]
    $property = if ($control -is [Windows.Controls.HeaderedContentControl]) { 'Header' }
                elseif ($control -is [Windows.Controls.ContentControl]) { 'Content' }
                else { 'Text' }
    $copy.fr[$key] = $control.$property
}
$messages = @{
    fr = @{
        host = 'Héberger et jouer'; join = 'Rejoindre la partie'; starting = 'Démarrage…'
        launched = 'Jeu lancé.'; ended = 'Partie terminée.'; failed = "Le jeu s’est arrêté (code {0})."
        cannotStart = 'Impossible de démarrer le lanceur. {0}'
        name = 'Saisissez un pseudo de 1 à 16 caractères ASCII.'
        session = 'Utilisez des lettres sans accent, des chiffres, des tirets ou des underscores.'
        address = 'Saisissez une IPv4 valide, par exemple 192.168.1.20.'
        hex = 'Saisissez six chiffres hexadécimaux, par exemple #67E7AB.'
    }
    en = @{
        host = 'Host and play'; join = 'Join session'; starting = 'Starting…'
        launched = 'Game launched.'; ended = 'Session ended.'; failed = 'The game stopped (code {0}).'
        cannotStart = 'Could not start the launcher. {0}'
        name = 'Enter a nickname with 1 to 16 ASCII characters.'
        session = 'Use letters, numbers, dashes or underscores.'
        address = 'Enter a valid IPv4 address, such as 192.168.1.20.'
        hex = 'Enter six hexadecimal digits, such as #67E7AB.'
    }
}
$preferencesPath = Join-Path $env:LOCALAPPDATA 'LuigisMansion-Online\Launcher.json'

function Get-Language {
    if ($ui.UiLanguage.SelectedIndex -eq 1) { 'en' } else { 'fr' }
}

function Get-OutfitColor {
    $color = $ui.OutfitColor.SelectedItem.Tag
    if ($color -eq 'custom') {
        $hex = $ui.CustomHex.Text.Trim()
        if ($hex -match '^#?([0-9A-Fa-f]{6})$') { return $Matches[1].ToUpperInvariant() }
        return $null
    }
    $color
}

function Show-Outfit {
    $ui.HexFields.Visibility = if ($ui.OutfitColor.SelectedItem.Tag -eq 'custom') { 'Visible' } else { 'Collapsed' }
    $color = Get-OutfitColor
    $ui.HexError.Text = if (!$color) { $messages[(Get-Language)].hex } else { '' }
    if ($color) {
        $preview = if ($color -in 'original', 'game') { '#62AC75' } else { '#' + $color }
        $brush = [Windows.Media.BrushConverter]::new().ConvertFromString($preview)
        $ui.HatPreview.Fill = $brush
        $ui.ShirtPreview.Fill = $brush
    }
}

function Get-Preferences {
    @{
        Interface = $ui.UiLanguage.SelectedIndex
        Game = $ui.GameLanguage.SelectedIndex
        Color = $ui.OutfitColor.SelectedIndex
        Custom = $ui.CustomHex.Text
    }
}

function Save-Preferences {
    $json = Get-Preferences | ConvertTo-Json -Compress
    if ($json -eq $initialPreferences) { return }
    try {
        $directory = Split-Path -Parent $preferencesPath
        [void][IO.Directory]::CreateDirectory($directory)
        [IO.File]::WriteAllText($preferencesPath, $json)
        $script:initialPreferences = $json
    } catch { Write-Warning $_.Exception.Message }
}

function Show-InterfaceLanguage {
    $language = Get-Language
    foreach ($key in $copy[$language].Keys) {
        $control = $ui[$key]
        $value = $copy[$language][$key]
        if ($control -is [Windows.Controls.HeaderedContentControl]) { $control.Header = $value }
        elseif ($control -is [Windows.Controls.ContentControl]) { $control.Content = $value }
        else { $control.Text = $value }
    }
    Show-Mode
    Show-Outfit
}

function Set-Status([string]$Message, [bool]$Problem = $false) {
    $ui.Status.Foreground = if ($Problem) { $errorBrush } else { $normal }
    $ui.Status.Text = $Message
}

function Show-Mode {
    $join = $ui.JoinMode.IsChecked
    $ui.Options.Visibility = if ($join) { 'Collapsed' } else { 'Visible' }
    $ui.HostFields.Visibility = if ($join) { 'Collapsed' } else { 'Visible' }
    $ui.JoinFields.Visibility = if ($join) { 'Visible' } else { 'Collapsed' }
    $ui.Play.Content = if ($join) { $messages[(Get-Language)].join } else { $messages[(Get-Language)].host }
    if ($state.Process) {
        $message = if ($state.Started) { $messages[(Get-Language)].launched } else { $messages[(Get-Language)].starting }
        Set-Status $message
    } else { Set-Status '' }
}

function Set-Busy([bool]$Busy) {
    foreach ($name in 'Modes', 'Fields', 'Play', 'Solo') { $ui[$name].IsEnabled = !$Busy }
}

function Set-FieldMessage($Label, [string]$Message, [bool]$Problem) {
    $Label.Foreground = if ($Problem) { $errorBrush } else { $normal }
    $Label.Text = $Message
}

function Start-Session([string]$Mode) {
    if ($state.Process) { return }
    $language = Get-Language
    $color = Get-OutfitColor
    if (!$color) {
        $ui.Pages.SelectedItem = $ui.CharacterTab
        [void]$ui.CustomHex.Focus()
        return
    }
    Save-Preferences
    $nickname = $ui.Nickname.Text.Trim()
    $session = $ui.SessionName.Text.Trim()
    $server = $ui.Address.Text.Trim()
    if ($Mode -ne 'Solo') {
        if ($nickname -notmatch '^[ -~]{1,16}$') {
            $ui.NameError.Text = $messages[$language].name
            $ui.NameError.Visibility = 'Visible'
            [void]$ui.Nickname.Focus()
            return
        }
        if ($Mode -eq 'Host' -and $session -and $session -notmatch '^[A-Za-z0-9_-]{1,32}$') {
            Set-FieldMessage $ui.SessionHelp $messages[$language].session $true
            [void]$ui.SessionName.Focus()
            return
        }
        $ip = $null
        if ($Mode -eq 'Join' -and ($server -notmatch '^(\d{1,3}\.){3}\d{1,3}$' -or
                ![Net.IPAddress]::TryParse($server, [ref]$ip) -or $ip.ToString() -ne $server)) {
            Set-FieldMessage $ui.AddressHelp $messages[$language].address $true
            [void]$ui.Address.Focus()
            return
        }
    }

    $state.Path = Join-Path ([IO.Path]::GetTempPath()) "LuigisMansion-Launcher-$([guid]::NewGuid()).txt"
    $state.Started = $false
    $command = @"
try {
    `$options = @{ Mode = `$env:LM_LAUNCH_MODE; StatusPath = `$env:LM_LAUNCH_STATUS }
    if (`$env:LM_LAUNCH_MODE -ne 'Solo') {
        `$options.PlayerName = `$env:LM_LAUNCH_NAME
        `$options.GhostCount = [int]`$env:LM_LAUNCH_GHOSTS
    }
    if (`$env:LM_LAUNCH_MODE -eq 'Join') { `$options.Server = `$env:LM_LAUNCH_ADDRESS }
    if (`$env:LM_LAUNCH_MODE -eq 'Host' -and `$env:LM_LAUNCH_SESSION) { `$options.Session = `$env:LM_LAUNCH_SESSION }
    if (`$env:LM_LAUNCH_OUTFIT -ne 'game') { `$options.OutfitColor = `$env:LM_LAUNCH_OUTFIT }
    if ([int]`$env:LM_LAUNCH_GAME_LANGUAGE -gt 0) {
        `$options.GameLanguage = [int]`$env:LM_LAUNCH_GAME_LANGUAGE
    }
    & `$env:LM_LAUNCH_SCRIPT @options
    exit 0
} catch {
    if ([IO.File]::Exists(`$env:LM_LAUNCH_STATUS)) {
        [IO.File]::WriteAllText(`$env:LM_LAUNCH_STATUS, 'error:' + `$_.Exception.Message)
    }
    exit 1
}
"@
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $PSHOME 'powershell.exe'
    $start.Arguments = "-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand $encoded"
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.EnvironmentVariables['LM_LAUNCH_SCRIPT'] = Join-Path $PSScriptRoot 'launch_online.ps1'
    $start.EnvironmentVariables['LM_LAUNCH_STATUS'] = $state.Path
    $start.EnvironmentVariables['LM_LAUNCH_MODE'] = $Mode
    $start.EnvironmentVariables['LM_LAUNCH_NAME'] = $nickname
    $start.EnvironmentVariables['LM_LAUNCH_SESSION'] = $session
    $start.EnvironmentVariables['LM_LAUNCH_ADDRESS'] = $server
    $start.EnvironmentVariables['LM_LAUNCH_OUTFIT'] = $color
    $start.EnvironmentVariables['LM_LAUNCH_GAME_LANGUAGE'] = [string]$ui.GameLanguage.SelectedIndex
    $start.EnvironmentVariables['LM_LAUNCH_GHOSTS'] = [string]($ui.GhostCount.SelectedIndex + 1)

    try {
        [IO.File]::WriteAllText($state.Path, '')
        $state.Process = [Diagnostics.Process]::Start($start)
        Set-Busy $true
        Set-Status $messages[$language].starting
        $timer.Start()
    } catch {
        Remove-Item -LiteralPath $state.Path -ErrorAction SilentlyContinue
        Set-Status ($messages[$language].cannotStart -f $_.Exception.Message) $true
    }
}

$timer = [Windows.Threading.DispatcherTimer]::new()
$timer.Interval = [TimeSpan]::FromMilliseconds(180)
$timer.Add_Tick({
    $language = Get-Language
    $message = ''
    if ([IO.File]::Exists($state.Path)) {
        try { $message = [IO.File]::ReadAllText($state.Path) } catch [IO.IOException] { return }
    }
    if ($state.Process.HasExited) {
        $timer.Stop()
        $exitCode = $state.Process.ExitCode
        $state.Process.Dispose()
        $state.Process = $null
        Remove-Item -LiteralPath $state.Path -ErrorAction SilentlyContinue
        Set-Busy $false
        if ($message.StartsWith('error:')) { Set-Status $message.Substring(6) $true }
        elseif ($exitCode -ne 0) { Set-Status ($messages[$language].failed -f $exitCode) $true }
        else { Set-Status $messages[$language].ended }
    } elseif (!$state.Started -and $message -eq 'started') {
        $state.Started = $true
        Set-Status $messages[$language].launched
    }
})

if ([IO.File]::Exists($preferencesPath)) {
    try {
        $saved = [IO.File]::ReadAllText($preferencesPath) | ConvertFrom-Json
        foreach ($setting in @{ Interface = 'UiLanguage'; Game = 'GameLanguage'; Color = 'OutfitColor' }.GetEnumerator()) {
            $index = $saved.($setting.Key)
            $control = $ui[$setting.Value]
            if ($index -is [int] -and $index -ge 0 -and $index -lt $control.Items.Count) { $control.SelectedIndex = $index }
        }
        if ($saved.Custom -is [string] -and $saved.Custom -match '^#?[0-9A-Fa-f]{6}$') {
            $ui.CustomHex.Text = $saved.Custom
        }
    } catch { Write-Warning $_.Exception.Message }
}
$initialPreferences = Get-Preferences | ConvertTo-Json -Compress
Show-InterfaceLanguage
$ui.OutfitColor.Add_SelectionChanged({ Show-Outfit })
$ui.CustomHex.Add_TextChanged({ Show-Outfit })
$ui.UiLanguage.Add_SelectionChanged({ Show-InterfaceLanguage })

$ui.HostMode.Add_Checked({ Show-Mode })
$ui.JoinMode.Add_Checked({ Show-Mode })
$ui.Nickname.Add_TextChanged({ $ui.NameError.Visibility = 'Collapsed' })
$ui.SessionName.Add_TextChanged({ Set-FieldMessage $ui.SessionHelp $copy[(Get-Language)].SessionHelp $false })
$ui.Address.Add_TextChanged({ Set-FieldMessage $ui.AddressHelp $copy[(Get-Language)].AddressHelp $false })
$ui.Play.Add_Click({ if ($ui.JoinMode.IsChecked) { Start-Session 'Join' } else { Start-Session 'Host' } })
$ui.Solo.Add_Click({ Start-Session 'Solo' })
$window.Add_Closing({
    Save-Preferences
    $timer.Stop()
    if ($state.Process) { $state.Process.Dispose() }
    if ($state.Path) { Remove-Item -LiteralPath $state.Path -ErrorAction SilentlyContinue }
})
[void]$window.ShowDialog()

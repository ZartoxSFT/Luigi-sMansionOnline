[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationFramework

$layout = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'online_launcher.xaml') -Raw -Encoding UTF8
$window = [Windows.Markup.XamlReader]::Parse($layout)
$ui = @{}
foreach ($name in 'Modes', 'HostMode', 'JoinMode', 'Fields', 'Nickname', 'NameError', 'HostFields',
                 'SessionName', 'SessionHelp', 'JoinFields', 'Address', 'AddressHelp',
                 'GhostCount', 'Play', 'Status', 'Solo') {
    $ui[$name] = $window.FindName($name)
}

$state = @{ Process = $null; Path = $null; Started = $false }
$normal = [Windows.Media.Brushes]::LightGray
$errorBrush = [Windows.Media.BrushConverter]::new().ConvertFromString('#FFB5AE')
$sessionHint = $ui.SessionHelp.Text
$addressHint = $ui.AddressHelp.Text

function Set-Status([string]$Message, [bool]$Problem = $false) {
    $ui.Status.Foreground = if ($Problem) { $errorBrush } else { $normal }
    $ui.Status.Text = $Message
}

function Show-Mode {
    $join = $ui.JoinMode.IsChecked
    $ui.HostFields.Visibility = if ($join) { 'Collapsed' } else { 'Visible' }
    $ui.JoinFields.Visibility = if ($join) { 'Visible' } else { 'Collapsed' }
    $ui.Play.Content = if ($join) { 'Rejoindre la partie' } else { 'Héberger et jouer' }
    Set-Status ''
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
    $nickname = $ui.Nickname.Text.Trim()
    $session = $ui.SessionName.Text.Trim()
    $server = $ui.Address.Text.Trim()
    if ($Mode -ne 'Solo') {
        if ($nickname -notmatch '^[ -~]{1,16}$') {
            $ui.NameError.Text = 'Saisissez un pseudo de 1 à 16 caractères ASCII.'
            $ui.NameError.Visibility = 'Visible'
            [void]$ui.Nickname.Focus()
            return
        }
        if ($Mode -eq 'Host' -and $session -and $session -notmatch '^[A-Za-z0-9_-]{1,32}$') {
            Set-FieldMessage $ui.SessionHelp 'Utilisez des lettres sans accent, des chiffres, des tirets ou des underscores.' $true
            [void]$ui.SessionName.Focus()
            return
        }
        $ip = $null
        if ($Mode -eq 'Join' -and ($server -notmatch '^(\d{1,3}\.){3}\d{1,3}$' -or
                ![Net.IPAddress]::TryParse($server, [ref]$ip) -or $ip.ToString() -ne $server)) {
            Set-FieldMessage $ui.AddressHelp 'Saisissez une IPv4 valide, par exemple 192.168.1.20.' $true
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
    $start.EnvironmentVariables['LM_LAUNCH_GHOSTS'] = [string]($ui.GhostCount.SelectedIndex + 1)

    try {
        [IO.File]::WriteAllText($state.Path, '')
        $state.Process = [Diagnostics.Process]::Start($start)
        Set-Busy $true
        Set-Status 'Démarrage…'
        $timer.Start()
    } catch {
        Remove-Item -LiteralPath $state.Path -ErrorAction SilentlyContinue
        Set-Status "Impossible de démarrer le lanceur. $($_.Exception.Message)" $true
    }
}

$timer = [Windows.Threading.DispatcherTimer]::new()
$timer.Interval = [TimeSpan]::FromMilliseconds(180)
$timer.Add_Tick({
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
        elseif ($exitCode -ne 0) { Set-Status "Le jeu s’est arrêté (code $exitCode)." $true }
        else { Set-Status 'Partie terminée.' }
    } elseif (!$state.Started -and $message -eq 'started') {
        $state.Started = $true
        Set-Status 'Jeu lancé.'
    }
})

$ui.HostMode.Add_Checked({ Show-Mode })
$ui.JoinMode.Add_Checked({ Show-Mode })
$ui.Nickname.Add_TextChanged({ $ui.NameError.Visibility = 'Collapsed' })
$ui.SessionName.Add_TextChanged({ Set-FieldMessage $ui.SessionHelp $sessionHint $false })
$ui.Address.Add_TextChanged({ Set-FieldMessage $ui.AddressHelp $addressHint $false })
$ui.Play.Add_Click({ if ($ui.JoinMode.IsChecked) { Start-Session 'Join' } else { Start-Session 'Host' } })
$ui.Solo.Add_Click({ Start-Session 'Solo' })
$window.Add_Closing({
    $timer.Stop()
    if ($state.Process) { $state.Process.Dispose() }
    if ($state.Path) { Remove-Item -LiteralPath $state.Path -ErrorAction SilentlyContinue }
})
[void]$window.ShowDialog()

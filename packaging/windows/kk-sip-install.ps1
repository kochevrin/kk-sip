<#
.SYNOPSIS
    Installs kk-sip, and upgrades it whenever a newer MSI appears in a folder, without
    cutting anyone off in the middle of a call (docs/provisioning.md, "Updates").

.DESCRIPTION
    Run it as SYSTEM, again and again: from a Group Policy Preferences immediate task (it
    then runs at logon and at every policy refresh, about every 90 minutes), or from any
    scheduled task. It does nothing when kk-sip is up to date.

    When the newest kk-sip-<version>-windows-x64.msi in -Folder is newer than the installed
    kk-sip:
      - if a user of this computer is on a call in kk-sip, it waits for the next run;
      - otherwise it closes kk-sip, installs the MSI, and starts kk-sip again, minimized,
        for each user it closed it for. After a first install it starts kk-sip for the
        signed-in users kk-sip's policy is set for, so nobody has to wait for the next logon.

    kk-sip 0.4.1 and later tell it about calls with a file named after the user in
    %ProgramData%\kk-sip\busy, a folder this script creates. Older versions do not, so
    upgrading from them may close a call: drop the first MSI after hours.

    Log: %ProgramData%\kk-sip\update.log, and msiexec.log next to it.

.PARAMETER Folder
    Where the MSIs are, readable by the computer accounts, e.g. \\example.lan\NETLOGON\kk-sip.

.PARAMETER FirewallRemote
    Optional: the PBX's address(es), comma separated. Adds an inbound Windows Firewall rule
    that lets UDP from there in to kk-sip, so Windows never asks the user and a "Cancel"
    never becomes a Block rule that drops the first audio packets of a call.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File kk-sip-install.ps1 -Folder \\example.lan\NETLOGON\kk-sip -FirewallRemote 192.0.2.10
#>
param(
    [Parameter(Mandatory = $true)] [string] $Folder,
    [string] $FirewallRemote
)

$ErrorActionPreference = 'Stop'
$dataDir = Join-Path $env:ProgramData 'kk-sip'
$busyDir = Join-Path $dataDir 'busy'
$log = Join-Path $dataDir 'update.log'
$exe = Join-Path $env:ProgramFiles 'kk-sip\kk-sip.exe'

function Log([string] $text) {
    Add-Content -Path $log -Value ((Get-Date -Format 's') + ' ' + $text)
}

# Starts kk-sip in a signed-in user's session: a one-off task with the user's interactive
# token. Deleting the task afterwards leaves the started program running.
function Start-ForUser([string] $account) {
    $name = 'kk-sip start ' + [guid]::NewGuid()
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
        -ExecutionTimeLimit ([TimeSpan]::Zero)
    Register-ScheduledTask -TaskName $name -Settings $settings `
        -Action (New-ScheduledTaskAction -Execute $exe -Argument '--minimized') `
        -Principal (New-ScheduledTaskPrincipal -UserId $account -LogonType Interactive) | Out-Null
    try {
        Start-ScheduledTask -TaskName $name
        Start-Sleep -Seconds 5
    } finally {
        Unregister-ScheduledTask -TaskName $name -Confirm:$false
    }
    Log "started kk-sip for $account"
}

function Get-Owner($process) {
    $o = Invoke-CimMethod -InputObject $process -MethodName GetOwner
    $sid = (Invoke-CimMethod -InputObject $process -MethodName GetOwnerSid).Sid
    if ($o.ReturnValue -ne 0) { return $null }
    [pscustomobject]@{ Account = "$($o.Domain)\$($o.User)"; User = $o.User; Sid = $sid }
}

try {
    # The folder kk-sip marks calls in: every user may create and delete files there.
    if (-not (Test-Path $busyDir)) {
        New-Item -ItemType Directory -Path $busyDir -Force | Out-Null
        icacls $busyDir /grant '*S-1-5-32-545:(OI)(CI)M' | Out-Null
    }

    $pattern = '^kk-sip-([\d.]+)-windows-x64\.msi$'
    $msi = Get-ChildItem -Path $Folder -Filter 'kk-sip-*-windows-x64.msi' |
        Where-Object { $_.Name -match $pattern } |
        Sort-Object { [version]($_.Name -replace $pattern, '$1') } |
        Select-Object -Last 1
    $have = $null
    foreach ($key in 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*',
                     'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*') {
        Get-ItemProperty -Path $key -ErrorAction SilentlyContinue |
            Where-Object { $_.DisplayName -eq 'kk-sip' -and $_.DisplayVersion } |
            ForEach-Object { $have = [version]$_.DisplayVersion }
    }

    if ($msi) {
        $want = [version]($msi.Name -replace $pattern, '$1')
        # "0.4.0" as a version is older than "0.4.0.0": compare the first three parts.
        $haveCmp = if ($have) { [version]('{0}.{1}.{2}' -f $have.Major, $have.Minor, [Math]::Max($have.Build, 0)) }
        if (-not $have -or $haveCmp -lt $want) {
            $running = @(Get-CimInstance Win32_Process -Filter "Name = 'kk-sip.exe'")
            $owners = @($running | ForEach-Object { Get-Owner $_ } | Where-Object { $_ } |
                Sort-Object Account -Unique)
            $onCall = @($owners | Where-Object { Test-Path (Join-Path $busyDir $_.User.ToLower()) })
            if ($onCall) {
                Log ("$want waits: on a call: " + (($onCall | ForEach-Object Account) -join ', '))
                return
            }

            foreach ($p in $running) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
            $msiLog = Join-Path $dataDir 'msiexec.log'
            $p = Start-Process -FilePath msiexec.exe -Wait -PassThru `
                -ArgumentList "/i `"$($msi.FullName)`" /qn /norestart /l*v `"$msiLog`""
            Log ("install $want over " + $(if ($have) { $have } else { 'nothing' }) + ': msiexec exit ' + $p.ExitCode)

            if ($p.ExitCode -eq 0 -or $p.ExitCode -eq 3010) {
                $start = @($owners)
                if (-not $have) {
                    # First install: whoever is signed in and has kk-sip's policy.
                    $start += @(Get-CimInstance Win32_Process -Filter "Name = 'explorer.exe'" |
                        ForEach-Object { Get-Owner $_ } | Where-Object {
                            $_ -and (Test-Path "Registry::HKEY_USERS\$($_.Sid)\Software\Policies\kk-sip")
                        })
                }
                foreach ($u in @($start | Sort-Object Account -Unique)) {
                    try { Start-ForUser $u.Account } catch { Log ("start for $($u.Account): " + $_.Exception.Message) }
                }
            } elseif ($owners) {
                # Install failed: at least give people their phone back.
                foreach ($u in $owners) {
                    try { Start-ForUser $u.Account } catch { Log ("start for $($u.Account): " + $_.Exception.Message) }
                }
            }
        }
    }

    if ($FirewallRemote -and (Test-Path $exe) -and
        -not (Get-NetFirewallRule -Name 'kk-sip-pbx-in' -ErrorAction SilentlyContinue)) {
        New-NetFirewallRule -Name 'kk-sip-pbx-in' -DisplayName 'kk-sip (from the PBX)' -Direction Inbound `
            -Action Allow -Protocol UDP -Program $exe -RemoteAddress ($FirewallRemote -split '\s*,\s*') `
            -Profile Any -Description 'SIP and audio from the PBX to kk-sip (kk-sip-install.ps1).' | Out-Null
        Log "firewall rule kk-sip-pbx-in for $FirewallRemote"
    }
} catch {
    try { Log ('error: ' + $_.Exception.Message) } catch {}
    exit 1
}

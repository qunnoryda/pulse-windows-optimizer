param($Request, $Catalog)
$ErrorActionPreference = 'Stop'
function LocalText($russian,$english) {
    if ($Request.language -eq 'en') { return $english }
    return $russian
}
$WarningPreference = 'SilentlyContinue'
$ProgressPreference = 'SilentlyContinue'
$system = [Environment]::SystemDirectory
$services = @('DiagTrack','dmwappushservice','WSearch','SysMain','Spooler','bthserv','Fax','MapsBroker','RetailDemo')
$packages = [ordered]@{
    'Xbox'='Microsoft.GamingApp'; 'Xbox Game Bar'='Microsoft.XboxGamingOverlay'
    'Xbox Console Companion'='Microsoft.XboxApp'; 'Cortana'='Microsoft.549981C3F5F10'
    'Solitaire'='Microsoft.MicrosoftSolitaireCollection'; 'Skype'='Microsoft.SkypeApp'
    'News'='Microsoft.BingNews'; 'Weather'='Microsoft.BingWeather'; 'Your Phone'='Microsoft.YourPhone'
}
$base = [Microsoft.Win32.Registry]::LocalMachine
$userHive = [Microsoft.Win32.Registry]::CurrentUser
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$journalPath = "SOFTWARE\PulseOptimizer\v1\$sid"
$ultimate = 'e9a42b02-d5df-448d-aa00-03f14749eb61'
$pulsePlan = 'd40def96-c73a-4f94-91d1-509c0634483e'
$balanced = '381b4222-f694-41f0-9685-ff5bb260df2e'
$versionKey = $base.OpenSubKey('SOFTWARE\Microsoft\Windows NT\CurrentVersion')
try {
    $build = [int]$versionKey.GetValue('CurrentBuild')
    $edition = [string]$versionKey.GetValue('EditionID')
} finally { $versionKey.Dispose() }
function Native($exe, $arguments) {
    $out = & "$system\$exe" @arguments 2>&1
    if ($LASTEXITCODE -ne 0) { throw "$exe ($LASTEXITCODE) $($out -join ' ')" }
    return ($out -join ' ')
}
function Journal($id) {
    $key = $base.OpenSubKey($journalPath)
    if (!$key) { return }
    try {
        $raw = $key.GetValue($id)
        if ($null -ne $raw) { return ($raw | ConvertFrom-Json) }
    } finally { $key.Dispose() }
}
function Save($id, $state) {
    $key = $base.CreateSubKey($journalPath)
    try {
        if ($null -eq $key.GetValue($id)) {
            $key.SetValue($id, (@{state=$state} | ConvertTo-Json -Compress -Depth 10))
            $key.Flush()
        }
    } finally { $key.Dispose() }
}
function Forget($id) {
    $key = $base.OpenSubKey($journalPath, $true)
    if ($key) { try { $key.DeleteValue($id,$false) } finally { $key.Dispose() } }
}
function Hive($row) { if ($row.h -eq 'LM') { return $base }; return $userHive }
function ReadValue($row) {
    $key = (Hive $row).OpenSubKey($row.k)
    try {
        if (!$key -or $key.GetValueNames() -notcontains $row.n) {
            return @{present=$false;keyPresent=($null -ne $key)}
        }
        $type = $key.GetValueKind($row.n).ToString()
        $value = $key.GetValue($row.n,$null,'DoNotExpandEnvironmentNames')
        if ($type -eq 'Binary') { $value = [Convert]::ToBase64String($value) }
        return @{present=$true;keyPresent=$true;type=$type;value=$value}
    } finally { if ($key) { $key.Dispose() } }
}
function WriteValue($row,$state) {
    $hive = Hive $row
    if ($state.present) {
        $key = $hive.CreateSubKey($row.k)
        try {
            $v = $state.value
            switch ($state.type) {
                'DWord' { $v = [int]$v }
                'QWord' { $v = [long]$v }
                'Binary' { $v = [Convert]::FromBase64String($v) }
                'MultiString' { $v = [string[]]$v }
            }
            $key.SetValue($row.n,$v,$state.type)
        } finally { $key.Dispose() }
    } else {
        $key = $hive.OpenSubKey($row.k,$true)
        if ($key) {
            try { $key.DeleteValue($row.n,$false); $empty = !$key.ValueCount -and !$key.SubKeyCount } finally { $key.Dispose() }
            if ($empty -and !$state.keyPresent) { $hive.DeleteSubKey($row.k,$false) }
        }
    }
}
function ReadTicks {
    $store = ([wmiclass]'\\.\root\WMI:BcdStore').OpenStore('')
    if (!$store.ReturnValue) { throw (LocalText 'Хранилище BCD недоступно.' 'The BCD store is unavailable.') }
    $liveStore = [wmi]'\\.\root\WMI:BcdStore.FilePath=""'
    $entry = $liveStore.OpenObject('{fa926493-6f1c-4193-a414-58f0b2456d1e}')
    if (!$entry.ReturnValue) { throw (LocalText 'Текущая загрузочная запись недоступна.' 'The current boot entry is unavailable.') }
    $path = '\\.\root\WMI:BcdObject.Id="{0}",StoreFilePath=""' -f $entry.Object.Id
    $elements = ([wmi]$path).EnumerateElements()
    if (!$elements.ReturnValue) { throw (LocalText 'Не удалось прочитать параметры BCD.' 'Could not read the BCD settings.') }
    $result = @{}
    foreach ($pair in @(@('disabledynamictick',0x260000A5),@('useplatformtick',0x260000A4))) {
        $e = $elements.Elements | Where-Object Type -eq $pair[1] | Select-Object -First 1
        $result[$pair[0]] = if ($e) { [bool]$e.Boolean } else { $null }
    }
    return $result
}
function ReadTweak($t) {
    if ($t.minBuild -and $build -lt $t.minBuild) { throw (LocalText "Требуется сборка Windows $($t.minBuild) или новее." "Requires Windows build $($t.minBuild) or later.") }
    if ($t.editions -and $edition -notmatch "^($($t.editions))") { throw (LocalText 'Политика недоступна в этой редакции Windows.' 'This policy is unavailable in this Windows edition.') }
    switch ($t.id) {
        'power' {
            $active = Native 'powercfg.exe' @('/getactivescheme')
            $id = [regex]::Match($active,'(?i)[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}').Value
            if (!$id) { throw (LocalText 'Не удалось определить схему питания.' 'Could not determine the active power plan.') }
            return @{id=$id;hadPlan=(Native 'powercfg.exe' @('/list')).Contains($pulsePlan)}
        }
        'ticks' { return (ReadTicks) }
        'rss' { return @{mode=(Get-NetOffloadGlobalSetting).ReceiveSideScaling.ToString()} }
        'context' { if ($build -lt 22000) { throw (LocalText 'Доступно в Windows 11.' 'Available on Windows 11.') } }
    }
    return @{values=@(foreach ($row in $t.rows) { ReadValue $row })}
}
function Active($t,$s) {
    switch ($t.id) {
        'power' { return $s.id -in @($ultimate,$pulsePlan) }
        'ticks' { return ($s.disabledynamictick -eq $true -and $s.useplatformtick -eq $true) }
        'rss' { return $s.mode -eq 'Enabled' }
        'sticky' {
            $flags = 0
            return ($s.values[0].present -and [int]::TryParse([string]$s.values[0].value,[ref]$flags) -and ($flags -band 5) -eq 0)
        }
    }
    for ($i=0; $i -lt $t.rows.Count; $i++) {
        $v = $s.values[$i]; $row = $t.rows[$i]
        if (!$v.present -or $v.type -ne $row.t -or $v.value -cne $row.v) { return $false }
    }
    return $true
}
function WriteTweak($t,$state) {
    switch ($t.id) {
        'power' {
            if ($state.id -notmatch '^[\da-fA-F]{8}(-[\da-fA-F]{4}){3}-[\da-fA-F]{12}$') { throw (LocalText 'Неверный GUID питания.' 'Invalid power plan GUID.') }
            $listed = Native 'powercfg.exe' @('/list')
            if ($state.id -eq $pulsePlan -and !$listed.Contains($pulsePlan)) {
                $null = Native 'powercfg.exe' @('/duplicatescheme',$ultimate,$pulsePlan)
            }
            $null = Native 'powercfg.exe' @('/setactive',$state.id)
            if (!$state.hadPlan -and $state.id -ne $pulsePlan -and $listed.Contains($pulsePlan)) {
                $null = Native 'powercfg.exe' @('/delete',$pulsePlan)
            }
            return
        }
        'ticks' {
            $current = ReadTicks
            foreach ($name in @('disabledynamictick','useplatformtick')) {
                $v = $state.$name
                if ($null -eq $v) {
                    if ($null -ne $current.$name) { $null = Native 'bcdedit.exe' @('/deletevalue','{current}',$name) }
                } else {
                    $bit = if ($v) { 'yes' } else { 'no' }
                    $null = Native 'bcdedit.exe' @('/set','{current}',$name,$bit)
                }
            }
            return
        }
        'rss' { Set-NetOffloadGlobalSetting -ReceiveSideScaling $state.mode -ErrorAction Stop; return }
    }
    for ($i=0; $i -lt $t.rows.Count; $i++) { WriteValue $t.rows[$i] $state.values[$i] }
}
function Target($t,$enable,$before) {
    switch ($t.id) {
        'power' { if ($enable) { return @{id=$pulsePlan;hadPlan=$true} }; return @{id=$balanced;hadPlan=$true} }
        'ticks' { if ($enable) { return @{disabledynamictick=$true;useplatformtick=$true} }; return @{disabledynamictick=$null;useplatformtick=$null} }
        'rss' { return @{mode='Enabled'} }
        'sticky' {
            $flags = [int]$t.rows[0].d
            if ($enable) {
                $current = 0
                if ($before.values[0].present -and [int]::TryParse([string]$before.values[0].value,[ref]$current)) { $flags = $current }
                $flags = $flags -band (-bnot 5)
            }
            return @{values=@(@{present=$true;type='String';value=[string]$flags})}
        }
    }
    return @{values=@(foreach ($r in $t.rows) {
        if ($enable) { @{present=$true;type=$r.t;value=$r.v} }
        elseif ($null -ne $r.d) { @{present=$true;type=$r.t;value=$r.d} }
        else { @{present=$false;keyPresent=($t.id -ne 'context')} }
    })}
}
function ChangeTweak($t,$enable) {
    $before = ReadTweak $t
    $saved = Journal $t.id
    if ($enable -and (Active $t $before)) { return }
    if (!$enable -and !$saved -and !(Active $t $before)) { return }
    $target = if (!$enable -and $saved) { $saved.state } else { Target $t $enable $before }
    if ($enable) { Save $t.id $before }
    try { WriteTweak $t $target }
    catch {
        $reason = $_.Exception.Message
        try { WriteTweak $t $before; if (!$saved) { Forget $t.id } }
        catch { throw (LocalText "$reason / Ошибка отката: $($_.Exception.Message)" "$reason / Rollback failed: $($_.Exception.Message)") }
        throw $reason
    }
    if (!$enable) { Forget $t.id }
}
function ServiceState($name) {
    $svc = Get-Service -Name $name
    $key = $base.OpenSubKey("SYSTEM\CurrentControlSet\Services\$name")
    try { return @{name=$name;mode=[int]$key.GetValue('Start');delayed=[bool]$key.GetValue('DelayedAutoStart',0);
        running=$svc.Status.ToString();deps=@($svc.DependentServices | ForEach-Object Name)} }
    finally { $key.Dispose(); $svc.Dispose() }
}
function ChangeService($name,$mode) {
    if ($services -notcontains $name) { throw (LocalText 'Неизвестная служба.' 'Unknown service.') }
    $before = ServiceState $name
    $id = "svc.$name"
    $state = if ($mode -eq 'restore') {
        $saved = Journal $id
        if (!$saved) { throw (LocalText 'Копия режима службы отсутствует.' 'No backup exists for this service startup type.') }
        $saved.state
    } else {
        if ($mode -notin @('manual','disabled')) { throw (LocalText 'Недопустимый режим службы.' 'Invalid service startup type.') }
        @{mode=(@{manual=3;disabled=4}[$mode]);delayed=$false}
    }
    if ($state.mode -eq 4 -and $before.deps.Count) { throw (LocalText "Зависят от $name — $($before.deps -join ', ')." "Services that depend on ${name}: $($before.deps -join ', ').") }
    $word = @('boot','system','auto','demand','disabled')[[int]$state.mode]
    if ($state.mode -eq 2 -and $state.delayed) { $word='delayed-auto' }
    if ($mode -ne 'restore') { Save $id $before }
    $null = Native 'sc.exe' @('config',$name,'start=',$word)
    if ($mode -eq 'restore') { Forget $id }
}
function StartupRows {
    foreach ($scope in @('CU','LM','LM32')) {
        $h = if ($scope -eq 'CU') { $userHive } else { $base }
        $root = 'SOFTWARE\Microsoft\Windows\CurrentVersion'
        $runRoot = if ($scope -eq 'LM32') { 'SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion' } else { $root }
        $approved = if ($scope -eq 'LM32') { 'Run32' } else { 'Run' }
        $run = $h.OpenSubKey("$runRoot\Run")
        if (!$run) { continue }
        try {
            foreach ($name in $run.GetValueNames()) {
                $hiveId = if ($scope -eq 'CU') { 'CU' } else { 'LM' }
                $row = @{h=$hiveId;k="$root\Explorer\StartupApproved\$approved";n=$name}
                $v = ReadValue $row
                $bytes = if ($v.present -and $v.type -eq 'Binary') { [Convert]::FromBase64String($v.value) }
                $code = if (!$v.present) {2} elseif ($bytes.Length -ge 12) {$bytes[0]} else {0}
                $hash = [Security.Cryptography.SHA256]::Create()
                try { $id = [BitConverter]::ToString($hash.ComputeHash([Text.Encoding]::UTF8.GetBytes("$scope/$name"))).Replace('-','') } finally { $hash.Dispose() }
                @{id="run.$id";name=$name;scope=$scope;enabled=($code -in @(2,6));available=($code -in @(2,3,6,7));row=$row}
            }
        } finally { $run.Dispose() }
    }
}
function ChangeStartup($id,$mode) {
    $item = StartupRows | Where-Object id -eq $id | Select-Object -First 1
    if (!$item -or !$item.available) { throw (LocalText 'Запись автозагрузки изменилась или недоступна.' 'The startup entry changed or is unavailable.') }
    if ($mode -eq 'restore') {
        $saved = Journal $id
        if (!$saved) { throw (LocalText 'Копия автозагрузки отсутствует.' 'No backup exists for this startup entry.') }
        WriteValue $item.row $saved.state
        Forget $id
    } else {
        $old = ReadValue $item.row
        $bytes = New-Object byte[] 12
        if ($mode -eq 'disable') {
            $bytes[0]=3; [BitConverter]::GetBytes([DateTime]::UtcNow.ToFileTimeUtc()).CopyTo($bytes,4)
        } elseif ($mode -eq 'enable') { $bytes[0]=2 } else { throw (LocalText 'Неизвестное действие.' 'Unknown action.') }
        Save $id $old
        WriteValue $item.row @{present=$true;type='Binary';value=[Convert]::ToBase64String($bytes)}
    }
}
function InstalledPrograms {
    $sources = @(
        @{hive=$userHive;scope='user';path='SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall'}
        @{hive=$base;scope='machine';path='SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall'}
        @{hive=$base;scope='machine';path='SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall'}
    )
    $incomplete = $false
    $items = @(foreach ($source in $sources) {
        try {
            $root = $source.hive.OpenSubKey($source.path)
            if (!$root) { continue }
            try {
                foreach ($id in $root.GetSubKeyNames()) {
                    try {
                        $item = $root.OpenSubKey($id)
                        if (!$item) { continue }
                        try {
                            if ($item.GetValue('SystemComponent') -eq 1 -or $item.GetValue('ParentKeyName')) { continue }
                            $name = ([string]$item.GetValue('DisplayName')).Trim()
                            if (!$name) { continue }
                            @{
                                name=$name; scope=$source.scope
                                publisher=([string]$item.GetValue('Publisher')).Trim()
                                version=([string]$item.GetValue('DisplayVersion')).Trim()
                            }
                        } finally { $item.Dispose() }
                    } catch { $incomplete = $true }
                }
            } finally { $root.Dispose() }
        } catch { $incomplete = $true }
    })
    $sorted = @($items | Sort-Object -Property { $_.name },{ $_.publisher },{ $_.version },{ $_.scope } -Unique)
    return @{items=$sorted;incomplete=$incomplete}
}
function WindowsMaintenanceState {
    $maintenance = @{updateRebootRequired=$null;defenderRealtime=$null;defenderSignatureDate=$null}
    try {
        $updateInfo = New-Object -ComObject Microsoft.Update.SystemInfo
        $maintenance.updateRebootRequired = $updateInfo.RebootRequired
    } catch {}
    try {
        $defender = Get-MpComputerStatus -ErrorAction Stop
        $maintenance.defenderRealtime = $defender.RealTimeProtectionEnabled
        $signatureDate = $defender.AntivirusSignatureLastUpdated
        if ($signatureDate -is [DateTime] -and $signatureDate.Year -gt 1601) {
            $maintenance.defenderSignatureDate = $signatureDate.ToString('yyyy-MM-dd HH:mm', [Globalization.CultureInfo]::InvariantCulture)
        }
    } catch {}
    return $maintenance
}
function Snapshot {
    $settings = @{}
    foreach ($t in $Catalog) {
        try {
            $s = ReadTweak $t
            $settings[$t.id] = @{active=(Active $t $s);available=$true;saved=($null -ne (Journal $t.id))}
            if ($t.id -eq 'hags') { $settings[$t.id].mode = if ($s.values[0].present) { [int]$s.values[0].value } else { 0 } }
        } catch { $settings[$t.id] = @{available=$false;error=$_.Exception.Message} }
    }
    $svcList = @(foreach ($name in $services) {
        try { $s = ServiceState $name; $s.saved=($null -ne (Journal "svc.$name")); $s } catch { @{name=$name;error=$_.Exception.Message} }
    })
    $warnings = @()
    try { $installed = @(Get-AppxPackage | ForEach-Object Name)
        $apps = @(foreach ($label in $packages.Keys) { @{label=$label;name=$packages[$label];installed=($packages[$label] -in $installed)} })
    } catch { $apps=@(); $warnings += $_.Exception.Message }
    try { $startup = @(StartupRows | ForEach-Object { $_.saved=($null -ne (Journal $_.id)); $_.Remove('row'); $_ }) }
    catch { $startup=@(); $warnings += $_.Exception.Message }
    try {
        $dg = Get-CimInstance -Namespace root\Microsoft\Windows\DeviceGuard -ClassName Win32_DeviceGuard
        $vbsMode = [int]$dg.VirtualizationBasedSecurityStatus
        $vbs = LocalText (@('выключена','настроена','активна')[$vbsMode]) (@('off','configured','running')[$vbsMode])
        $integrity = if (2 -in $dg.SecurityServicesRunning) {LocalText 'активна' 'on'} else {LocalText 'выключена' 'off'}
        $security = LocalText "VBS — $vbs. Целостность памяти — $integrity." "VBS: $vbs. Memory integrity: $integrity."
    } catch { $security=(LocalText 'Состояние Device Guard недоступно.' 'Device Guard status is unavailable.') }
    return @{settings=$settings;services=$svcList;apps=$apps;startup=$startup;security=$security;warnings=$warnings;maintenance=(WindowsMaintenanceState)}
}
function TweakById($id) {
    $t = $Catalog | Where-Object id -ceq $id | Select-Object -First 1
    if (!$t) { throw (LocalText 'Неизвестный параметр профиля.' 'Unknown profile setting.') }; return $t
}
function PresetTweak($id) {
    if ($id -ne 'hags-off') { return (TweakById $id) }
    $t = (TweakById 'hags').PSObject.Copy()
    $row = $t.rows[0].PSObject.Copy()
    $row.v = 1
    $t.rows = @($row)
    return $t
}
function InvokePulse {
    switch ($Request.action) {
        'snapshot' { return (Snapshot) }
        'programs' { return (InstalledPrograms) }
        'tweak' { ChangeTweak (TweakById $Request.id) ([bool]$Request.enable) }
        'preset' {
            $done = @()
            if ('hags' -in $Request.ids -and 'hags-off' -in $Request.ids) { throw (LocalText 'Противоречащие режимы HAGS.' 'The HAGS modes conflict.') }
            foreach ($id in $Request.ids) { $null = ReadTweak (PresetTweak $id) }
            foreach ($id in $Request.ids) {
                try { ChangeTweak (PresetTweak $id) $true; $done += $id }
                catch { throw (LocalText "Применено: $($done -join ', '). $id — $($_.Exception.Message)" "Applied: $($done -join ', '). $id — $($_.Exception.Message)") }
            }
        }
        'reset' {
            $errors = @()
            foreach ($t in $Catalog) { if (Journal $t.id) { try { ChangeTweak $t $false } catch { $errors+="$($t.id): $_" } } }
            foreach ($name in $services) { if (Journal "svc.$name") { try { ChangeService $name 'restore' } catch { $errors+="$name — $_" } } }
            foreach ($item in (StartupRows)) { if (Journal $item.id) { try { ChangeStartup $item.id 'restore' } catch { $errors+="$($item.name): $_" } } }
            if ($errors) { throw ($errors -join [Environment]::NewLine) }
        }
        'service' { ChangeService $Request.id $Request.mode }
        'startup' { ChangeStartup $Request.id $Request.mode }
        'remove' {
            foreach ($name in $Request.ids) { if ($name -notin $packages.Values) { throw (LocalText 'Неизвестный пакет.' 'Unknown package.') } }
            $removed=@()
            foreach ($name in $Request.ids) {
                try { Get-AppxPackage -Name $name | Remove-AppxPackage -ErrorAction Stop; $removed+=$name }
                catch { throw (LocalText "Обработано: $($removed -join ', '). $name — $_" "Processed: $($removed -join ', '). $name — $_") }
            }
        }
        'dns' { $null = Native 'ipconfig.exe' @('/flushdns') }
        'restorepoint' {
            $point = Get-ComputerRestorePoint | Sort-Object SequenceNumber | Select-Object -Last 1
            Checkpoint-Computer -Description 'Pulse Optimizer' -RestorePointType MODIFY_SETTINGS
            $last = Get-ComputerRestorePoint | Sort-Object SequenceNumber | Select-Object -Last 1
            if (!$last -or ($point -and $last.SequenceNumber -le $point.SequenceNumber) -or $last.Description -ne 'Pulse Optimizer') { throw (LocalText 'Новая точка не создана. Проверьте защиту системы и интервал создания точек.' 'No restore point was created. Check system protection and the restore point interval.') }
        }
        default { throw (LocalText 'Неизвестная операция.' 'Unknown operation.') }
    }
    return @{message=(LocalText 'Операция завершена.' 'Operation completed.')}
}
InvokePulse

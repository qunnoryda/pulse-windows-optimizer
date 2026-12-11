# Windows PowerShell 5.1. The live smoke path only reads Windows configuration.
param([switch]$Live)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$utf8=New-Object Text.UTF8Encoding($false)
$source=[IO.File]::ReadAllText("$root/src/engine.ps1",$utf8)
$catalog=[IO.File]::ReadAllText("$root/assets/catalog.json",$utf8) | ConvertFrom-Json
$tokens=$null; $errors=$null
$ast=[Management.Automation.Language.Parser]::ParseInput($source,[ref]$tokens,[ref]$errors)
if ($errors.Count) { throw ($errors -join [Environment]::NewLine) }
if ($catalog.Count -lt 70) {throw 'Expanded tweak catalog is missing'}
if (($catalog | Group-Object id | Where-Object Count -ne 1)) {throw 'Duplicate catalog id'}
$paths = @{}
foreach ($tweak in $catalog) {
    if ($tweak.tab -notin @(1,2,3,5) -or $tweak.risk -notin @(0,1,2) -or !$tweak.title -or !$tweak.desc) {
        throw "Invalid card metadata: $($tweak.id)"
    }
    if (!$tweak.rows.Count -and $tweak.id -notin @('power','ticks','rss')) { throw "Tweak has no implementation: $($tweak.id)" }
    foreach ($row in $tweak.rows) {
        $key = "$($row.h)/$($row.k)/$($row.n)"
        if ($paths.ContainsKey($key)) { throw "Duplicate registry target: $key" }
        $paths[$key]=$tweak.id
        if ($row.h -notin @('CU','LM') -or !$row.k -or $row.t -notin @('DWord','String')) { throw "Invalid registry target: $key" }
        if (($row.t -eq 'String') -ne ($row.v -is [string])) {throw "Invalid value type: $key"}
    }
}
if ($ast.EndBlock.Statements[-1].Extent.Text -ne 'InvokePulse') {throw 'Unexpected engine entry point'}
# Load the actual functions without dispatching operations. Substitute only storage adapters.
$definition=$source.Substring(0,$ast.EndBlock.Statements[-1].Extent.StartOffset)
. ([scriptblock]::Create($definition)) @{action='snapshot'} $catalog
$backups=@{}; $writes=0; $fault=$false
$liveValues=@{values=@(@{present=$true;type='DWord';value=4},@{present=$false;keyPresent=$true})}
function ReadTweak($t) {return $liveValues}
function Journal($id) {return $backups[$id]}
function Save($id,$s) {if (!$backups.ContainsKey($id)) {$backups[$id]=@{state=$s}}}
function Forget($id) {$backups.Remove($id)}
function WriteTweak($t,$s) {
    $script:writes++
    $script:liveValues=$s
    if ($script:fault) {$script:fault=$false;throw 'simulated failure after write'}
}
function Assert($truth,$message) {if (!$truth) {throw $message}}
$t=@{id='sample';rows=@(@{t='DWord';v=0;d=$null},@{t='String';v='High';d=$null})}
$original=$liveValues | ConvertTo-Json -Compress -Depth 10
ChangeTweak $t $true
Assert (Active $t $liveValues) 'Tweak did not apply'
ChangeTweak $t $true
Assert ($writes -eq 1) 'Apply was not idempotent'
ChangeTweak $t $false
Assert (($liveValues | ConvertTo-Json -Compress -Depth 10) -eq $original) 'Restore lost original state'
Assert ($backups.Count -eq 0) 'Restore kept backup'
$fault=$true; $failed=$false
try {ChangeTweak $t $true} catch {$failed=$true}
Assert $failed 'Write failure was hidden'
Assert (($liveValues | ConvertTo-Json -Compress -Depth 10) -eq $original) 'Failed write lost original state'
Assert ($backups.Count -eq 0) 'Rollback left a new backup'
$unknown=$false
try {$null=TweakById 'unlisted'} catch {$unknown=$true}
Assert $unknown 'Unknown id accepted'
$sticky=TweakById 'sticky'
$before=@{values=@(@{present=$true;type='String';value='511'})}
$target=Target $sticky $true $before
Assert ($target.values[0].value -eq '506') 'Sticky Keys changed unrelated flags'
Assert (Active $sticky $target) 'Sticky Keys state does not match the bitmask'
$off=PresetTweak 'hags-off'
Assert ($off.rows[0].v -eq 1 -and (TweakById 'hags').rows[0].v -eq 2) 'HAGS preset modified the catalog'
foreach ($setting in $catalog) {
    if (!$setting.rows.Count) { continue }
    $script:liveValues=@{values=@(foreach($row in $setting.rows){@{present=$false;keyPresent=$false}})}
    ChangeTweak $setting $true
    Assert (Active $setting $script:liveValues) "Catalog setting did not apply: $($setting.id)"
    ChangeTweak $setting $false
    Assert (!(Active $setting $script:liveValues)) "Catalog setting did not restore: $($setting.id)"
    Assert ($backups.Count -eq 0) "Backup left behind: $($setting.id)"
}
Write-Output 'PASS catalog, parsing, apply, idempotency, exact restore, partial failure, unknown id'
if ($Live) {
    $programs=& ([scriptblock]::Create($source)) @{action='programs'} $catalog
    Assert ($programs.items -is [array] -and $programs.incomplete -is [bool]) 'Invalid program list'
    foreach ($program in $programs.items) {
        Assert ($program.name -and $program.scope -in @('user','machine')) 'Invalid installed program entry'
    }
    Write-Output ("PASS program list: {0} entries" -f $programs.items.Count)
    $state=& ([scriptblock]::Create($source)) @{action='snapshot'} $catalog
    Assert ($state.settings.Count -eq $catalog.Count) 'Snapshot incomplete'
    Assert ($state.services.Count -eq 9) 'Service enumeration incomplete'
    foreach ($flag in @('updateRebootRequired','defenderRealtime')) {
        Assert ($state.maintenance.ContainsKey($flag)) "Missing maintenance flag: $flag"
        $value = $state.maintenance[$flag]
        Assert ($null -eq $value -or $value -is [bool]) "Invalid maintenance flag: $flag"
    }
    Assert ($state.maintenance.ContainsKey('defenderSignatureDate')) 'Missing Defender signature date'
    $signatureDate = $state.maintenance.defenderSignatureDate
    Assert ($null -eq $signatureDate -or $signatureDate -match '^\d{4}-\d{2}-\d{2} \d{2}:\d{2}$') 'Invalid Defender signature date'
    foreach ($t in $catalog) {
        $s=$state.settings[$t.id]
        if (!$s.available) {Write-Output "$($t.id): $($s.error)"}
    }
    Write-Output ("PASS live read: {0} settings, {1} services, {2} package candidates, {3} startup records, {4} warnings" -f $state.settings.Count,$state.services.Count,$state.apps.Count,$state.startup.Count,$state.warnings.Count)
    Write-Output ('Maintenance status: ' + ($state.maintenance | ConvertTo-Json -Compress))
    foreach ($warning in $state.warnings) {Write-Output $warning}
}

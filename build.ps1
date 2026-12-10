param([switch]$VerifyDesktop)
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    function Run($exe, $arguments) {
        & $exe @arguments
        if ($LASTEXITCODE -ne 0) { throw "$exe failed ($LASTEXITCODE)" }
    }
    function Dependency($name, $repository, $tag, $commit) {
        $path = "build/deps/$name"
        if (!(Test-Path "$path/.git")) {
            Run git @('clone','--depth','1','--branch',$tag,$repository,$path)
        }
        $checkout = (Resolve-Path $path).Path.Replace('\','/')
        if ((git -c "safe.directory=$checkout" -C $path rev-parse HEAD) -ne $commit) { throw "Unexpected revision of $name in $path" }
    }
    Dependency imgui https://github.com/ocornut/imgui.git v1.92.5 6d910d5487d11ca567b61c7824b0c78c569d62f0
    Dependency json https://github.com/nlohmann/json.git v3.12.0 55f93686c01528224f448c19128836e7df245f72
    $finder = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $finder -all -products '*' -property installationPath | Where-Object { Test-Path "$_\VC\Tools\MSVC" } | Select-Object -First 1
    if (!$vs) { throw 'Install Visual Studio Build Tools with Desktop development with C++.' }
    $tools = Get-ChildItem "$vs\VC\Tools\MSVC" -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    $kits = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
    $sdk = Get-ChildItem "$kits\Include" -Directory | Where-Object { Test-Path "$($_.FullName)\um\Windows.h" } | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if (!$sdk) { throw 'Windows SDK was not found.' }
    $version = $sdk.Name
    $env:PATH = "$($tools.FullName)\bin\Hostx64\x64;$kits\bin\$version\x64;$env:PATH"
    $env:INCLUDE = "$($tools.FullName)\include;$kits\Include\$version\ucrt;$kits\Include\$version\shared;$kits\Include\$version\um;$kits\Include\$version\winrt"
    $env:LIB = "$($tools.FullName)\lib\x64;$kits\Lib\$version\ucrt\x64;$kits\Lib\$version\um\x64"
    $objects = 'build/obj'
    $null = New-Item -ItemType Directory -Force $objects,'dist'
    $sources = @('src/main.cpp','src/ui.cpp','src/worker.cpp','src/cleaner.cpp','src/monitor.cpp','src/language.cpp')
    $sources += @('imgui','imgui_widgets','imgui_tables','imgui_draw','backends/imgui_impl_win32') | ForEach-Object { "build/deps/imgui/$_.cpp" }
    Copy-Item build/deps/imgui/backends/imgui_impl_dx11.cpp "$objects/imgui_impl_dx11.cpp" -Force
    Run git @('apply','--no-index',"--directory=$objects",'patches/precompiled-shaders.patch')
    foreach ($stage in @('vs','ps')) {
        Run fxc.exe @('/nologo','/T',"${stage}_4_0",'/E','main','/O3','/Qstrip_debug','/Qstrip_reflect','/Vn',"pulse_$stage",'/Fh',"$objects/pulse_$stage.h","src/shaders/$stage.hlsl")
    }
    $sources += "$objects/imgui_impl_dx11.cpp"
    $flags = @('/nologo','/std:c++20','/EHsc','/utf-8','/O2','/MT','/DNDEBUG','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/DUNICODE','/D_UNICODE','/D_WIN32_WINNT=0x0A00',
        '/Ibuild/deps/imgui','/Ibuild/deps/imgui/backends','/Ibuild/deps/json/single_include',"/Fo$objects/")
    Run cl.exe ($flags + @('/c','/MP4') + $sources)
    Run rc.exe @('/nologo',"/fo$objects/pulse.res",'resources.rc')
    $link = @('/nologo','/SUBSYSTEM:WINDOWS','/MANIFEST:NO','/DYNAMICBASE','/NXCOMPAT','/OPT:REF','/OPT:ICF','/OUT:dist/Pulse.exe',"$objects/pulse.res")
    $link += $sources | ForEach-Object { "$objects/$([IO.Path]::GetFileNameWithoutExtension($_)).obj" }
    $link += @('user32.lib','gdi32.lib','d3d11.lib','dxgi.lib','dwmapi.lib','shell32.lib','ole32.lib','comdlg32.lib','userenv.lib','advapi32.lib','uuid.lib')
    Run link.exe $link
    Write-Host (Resolve-Path dist/Pulse.exe)
    if ($VerifyDesktop) {
        $null = New-Item -ItemType Directory -Force build/qa
        $testFlags = @($flags | Where-Object { $_ -notlike '/Fo*' }) + @('/DPULSE_DESKTOP_TEST','/Fobuild/qa/','/c','src/main.cpp','src/ui.cpp','src/cleaner.cpp')
        Run cl.exe $testFlags
        $testLink = @($link | Where-Object { $_ -notlike '/OUT:*' -and $_ -notin @("$objects/main.obj","$objects/ui.obj","$objects/cleaner.obj") })
        Run link.exe ($testLink + @('/OUT:build/qa/PulseProbe.exe','build/qa/main.obj','build/qa/ui.obj','build/qa/cleaner.obj'))
        $started = Get-Date
        $process = Start-Process -FilePath (Resolve-Path build/qa/PulseProbe.exe) -WorkingDirectory $PSScriptRoot -WindowStyle Hidden -PassThru
        if (!$process.WaitForExit(180000)) { $process.Kill(); throw 'Desktop probe timed out.' }
        $reportFile = Get-Item build/qa/report.json
        if ($reportFile.LastWriteTime -lt $started.AddSeconds(-1)) { throw "Desktop probe produced no new report (exit code $($process.ExitCode))." }
        $report = [IO.File]::ReadAllText($reportFile.FullName) | ConvertFrom-Json
        if ($process.ExitCode -ne 0 -or !$report.ok) { throw "Probe failed: $($report.error)" }
        $report | Select-Object pages,screens,fonts_and_motion,first_present_ms,working_set_bytes,frame_submission_p95_ms,fixture,state
    }
} finally { Pop-Location }

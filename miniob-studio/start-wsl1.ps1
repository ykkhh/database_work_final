[CmdletBinding()]
param(
    [ValidateSet('Build','Test','Start')] [string]$Action = 'Start',
    [string]$Distribution = 'MiniOB-Course',
    [string]$Rootfs,
    [string]$ObserverPath,
    [int]$Port = 6789
)
$ErrorActionPreference = 'Stop'
if ($Port -lt 1 -or $Port -gt 65535) { throw 'Invalid TCP port.' }
$project = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$workspace = (Resolve-Path (Join-Path $project '..\..')).Path
if (!$Rootfs) { $Rootfs = Join-Path $workspace '.ubuntu-noble-wsl.rootfs.tar.gz' }
if ($Distribution -notmatch '^[a-zA-Z0-9_-]+$') { throw 'Invalid WSL distribution name.' }

function Find-Distribution {
    Get-ChildItem 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Lxss' -ErrorAction SilentlyContinue |
        Get-ItemProperty | Where-Object DistributionName -EQ $Distribution | Select-Object -First 1
}
function Invoke-Linux {
    & wsl.exe -d $Distribution -u root -- @args
    if ($LASTEXITCODE -ne 0) { throw "WSL1 command exited with code $LASTEXITCODE." }
}
$registered = Find-Distribution
if (!$registered) {
    if (!(Test-Path -LiteralPath $Rootfs -PathType Leaf)) {
        throw "Ubuntu rootfs missing. Supply -Rootfs with the path to an Ubuntu WSL rootfs tarball."
    }
    $instance = Join-Path $workspace ('.wsl1-' + $Distribution)
    New-Item -ItemType Directory -Path $instance -Force | Out-Null
    & wsl.exe --import $Distribution $instance $Rootfs --version 1
    if ($LASTEXITCODE -ne 0) { throw 'WSL1 import failed. Enable Microsoft-Windows-Subsystem-Linux and complete the Windows-requested restart.' }
    $registered = Find-Distribution
}
$inventory = (wsl.exe --list --verbose | Out-String) -replace "`0", ''
if ($LASTEXITCODE -ne 0) { throw 'Could not read the WSL distribution inventory.' }
$distributionLine = $inventory -split '\r?\n' |
    Where-Object { $_ -match ('^\s*\*?\s*' + [regex]::Escape($Distribution) + '\s+') }
if (!$registered -or $distributionLine.Count -ne 1 -or $distributionLine -notmatch '\s1\s*$') {
    throw 'This launcher requires a registered WSL1 distribution.'
}

$unixProject = (Invoke-Linux wslpath -a ($project -replace '\\', '/')).Trim()
$build = '/root/.cache/miniob-course/build'
$binary = "$build/miniob/bin/observer"
if ($Action -eq 'Build') {
    Invoke-Linux apt-get update
    Invoke-Linux env DEBIAN_FRONTEND=noninteractive apt-get install -y build-essential cmake ninja-build bison flex python3
    Invoke-Linux bash "$unixProject/miniob/build-local.sh"
    return
}

& wsl.exe -d $Distribution -u root -- test -x $binary
$hasNativeBuild = $LASTEXITCODE -eq 0
if (!$ObserverPath -and !$hasNativeBuild) {
    $bundle = Join-Path $project 'miniob/build-wsl1/bin/observer'
    if (!(Test-Path -LiteralPath $bundle -PathType Leaf)) { throw 'Run -Action Build or pass -ObserverPath.' }
    $ObserverPath = $bundle
}
if ($ObserverPath) {
    $windowsBinary = (Resolve-Path -LiteralPath $ObserverPath).Path
    $linuxSource = (Invoke-Linux wslpath -a ($windowsBinary -replace '\\', '/')).Trim()
    Invoke-Linux mkdir -p /root/miniob-course-bin
    $binary = '/root/miniob-course-bin/observer'
    Invoke-Linux install -m 0755 $linuxSource $binary
    $libraries = Invoke-Linux ldd $binary
    if (($libraries -join ' ') -match 'not found') { throw "Missing observer runtime library: $libraries" }
    Invoke-Linux $binary -h
}
if ($Action -eq 'Test') {
    $experiment = Join-Path $project 'miniob/build-wsl1/bin/course_query_operators'
    if (!(Test-Path -LiteralPath $experiment)) { throw "Missing algorithm experiment: $experiment" }
    $experimentSource = (Invoke-Linux wslpath -a ((Resolve-Path -LiteralPath $experiment).Path -replace '\\', '/')).Trim()
    Invoke-Linux mkdir -p /root/miniob-course-bin
    Invoke-Linux install -m 0755 $experimentSource /root/miniob-course-bin/course_query_operators
    $failures = [System.Collections.Generic.List[string]]::new()
    function Run-Check([string]$Name, [scriptblock]$Action) {
        try { & $Action } catch { $failures.Add($Name); Write-Warning "$Name failed: $_" }
    }
    Run-Check 'Algorithm experiment' { Invoke-Linux /root/miniob-course-bin/course_query_operators }
    Run-Check 'Foreign key integration' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/key_constraints.py" $binary }
    Run-Check 'Clear database protection and restart' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/clear_database.py" $binary }
    Run-Check 'Semantic predicate integration' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/semantic_predicate.py" $binary }
    Run-Check 'Semantic error and cache contracts' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/semantic_contract.py" $binary }
    Run-Check 'Semantic Cascades decision contracts' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/semantic_decision.py" $binary }
    Run-Check 'Semantic predicate catalog and restart' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/semantic_catalog.py" $binary }
    Run-Check 'Original SQL fixtures' { Invoke-Linux python3 "$unixProject/miniob/test/case/verify_existing.py" $binary }
    Run-Check 'Storage and vector SQL regression' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/sql_storage_regressions.py" $binary }
    Run-Check 'Shop import and unaligned field regression' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/shop_import_regression.py" $binary }
    if ($hasNativeBuild) {
        Run-Check 'Original CTest suite' { Invoke-Linux ctest --test-dir "$build/miniob" --output-on-failure }
    } else {
        $prebuiltTests = Join-Path $workspace '.cross-build/tests'
        if (Test-Path -LiteralPath $prebuiltTests -PathType Container) {
            $suitePath = (Invoke-Linux wslpath -a ($prebuiltTests -replace '\\', '/')).Trim()
            Run-Check 'Original CTest suite' { Invoke-Linux python3 "$unixProject/miniob/test/integration_test/run_prebuilt_tests.py" $suitePath }
        } else { Write-Output 'Run -Action Build to include the original CTest suite.' }
    }
    if ($failures.Count) { throw ('Failed test groups: ' + ($failures -join ', ')) }
} else {
    Invoke-Linux mkdir -p /root/miniob-course-data
    & wsl.exe -d $Distribution -u root --cd /root/miniob-course-data -- $binary -P mysql -p $Port -f "$unixProject/miniob/etc/observer.ini"
    if ($LASTEXITCODE -ne 0) { throw "Observer exited with code $LASTEXITCODE." }
}

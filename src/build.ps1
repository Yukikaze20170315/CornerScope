[CmdletBinding()]
param(
    [string]$OutputDirectory,
    [ValidateRange(0,900)][int]$TestSeconds = 0,
    [switch]$BuildVerify,
    [ValidateSet('Windows','Gpm','Full','Paced')][string]$TestMode='Full'
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$originalInclude=$env:INCLUDE
$originalLib=$env:LIB
$originalPath=$env:PATH
$src=$PSScriptRoot
if(-not $OutputDirectory){$OutputDirectory=Join-Path $env:TEMP ('CornerScope-build-'+[guid]::NewGuid().ToString('N'))}
$out=[System.IO.Path]::GetFullPath($OutputDirectory)
if(Test-Path -LiteralPath $out){throw "Choose a new output folder. Already exists: $out"}
$vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(-not $vs){throw 'Install VS Build Tools with MSVC x64.'}
$vc=(Get-ChildItem -LiteralPath (Join-Path $vs 'VC\Tools\MSVC') -Directory | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).FullName
$sdk=(Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' -Name KitsRoot10).KitsRoot10
$v=(Get-ChildItem -LiteralPath (Join-Path $sdk 'Include') -Directory | Where-Object { $_.Name -match '^10\.' } | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).Name
$cudaCandidates = @(
    $env:CUDA_PATH,
    $env:CUDA_PATH_V13_5,
    'C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.5',
    $env:CUDA_PATH_V13_2,
    'C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.2'
) | Where-Object { $_ }
$cuda = $cudaCandidates | Where-Object { Test-Path -LiteralPath "$_\extras\CUPTI\include\cupti_pmsampling.h" } | Select-Object -First 1
if(-not $cuda){throw 'CUDA 13.x Toolkit and CUPTI headers are required.'}
$cl=Join-Path $vc 'bin\Hostx64\x64\cl.exe'
$rc=Join-Path $sdk "bin\$v\x64\rc.exe"
$null=[System.IO.Directory]::CreateDirectory($out)
$work=[System.IO.Directory]::CreateDirectory((Join-Path $out 'intermediate')).FullName
function Invoke-ScopeTool([string]$Program,[string[]]$Parameters) {
    & $Program @Parameters
    if($LASTEXITCODE -ne 0){throw "$Program returned $LASTEXITCODE"}
}
function Write-ScopeArchive([string]$Source,[string]$Dest,[int]$Graphs,[int]$Values) {
    $items=@(Get-ChildItem -LiteralPath $Source -File | Sort-Object Name)
    if($items.Length -ne 2 -or $items[0].Extension -ne '.sp2' -or $items[1].Extension -ne '.png'){throw 'Panel resources are incomplete.'}
    $sp=[IO.File]::ReadAllText($items[0].FullName)
    $rows=$sp.Split([char[]]@(13,10),[StringSplitOptions]::RemoveEmptyEntries)
    $bound=@{}
    $numGraphs=0
    $numValues=0
    foreach($row in $rows) {
        $node=([xml]("<row>"+$row+"</row>")).row
        if($row -match '^<SPVER>'){if([int]$node.SPVER -ne 200){throw 'Invalid version'};continue}
        if($row -match '^<SPWIDTH>'){if([int]$node.SPWIDTH -ne 1328 -or [int]$node.SPHEIGHT -ne 735){throw 'Unexpected dimensions'};continue}
        $id=$node.ID
        if($bound.ContainsKey($id)){throw "Duplicate binding $id"}
        $bound[$id]=$true
        $x=[int]$node.ITMX
        $y=[int]$node.ITMY
        if($x -lt 0 -or $x -ge 1328 -or $y -lt 0 -or $y -ge 735){throw "Invalid coordinates $id"}
        if($id -eq 'IMG'){
            if($node.IMGFIL -ne $items[1].Name){throw 'Image filename mismatch'}
        } elseif($id.StartsWith('[GRAPH]')) {
            $numGraphs++
            if($x+[int]$node.WID -gt 1328 -or $y+[int]$node.HEI -gt 735 -or [int]$node.MAXVAL -le [int]$node.MINVAL){throw "Invalid graph $id"}
        } elseif($id.StartsWith('[SIMPLE]')){$numValues++} else{throw "Unknown item $id"}
    }
    if($numGraphs -ne $Graphs -or $numValues -ne $Values){throw 'Unexpected item count'}
    foreach($i in 1..32){if(-not $bound["[GRAPH]SCPU$($i)UTI"] -or -not $bound["[SIMPLE]SCPU$($i)UTI"]){throw "Missing CPU $i"}}
    if($Dest -like '*-Plus.spzip'){
        foreach($i in 1..9){if(-not $bound["[GRAPH]SREGVALD$i"] -or -not $bound["[SIMPLE]SREGVALS$i"]){throw "Missing hardware counter $i"}}
    }
    $zip=[IO.Compression.ZipFile]::Open($Dest,[IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach($file in $items){$null=[IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,$file.FullName,$file.Name,[IO.Compression.CompressionLevel]::Optimal)}
    } finally {$zip.Dispose()}
    $archive=[IO.Compression.ZipFile]::OpenRead($Dest)
    try {
        foreach($file in $items) {
            $inputStream=$archive.GetEntry($file.Name).Open()
            try {
                $hash=(Get-FileHash -InputStream $inputStream -Algorithm SHA256).Hash
                if($hash -ne (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash){throw 'Archive round trip mismatch'}
            } finally {$inputStream.Dispose()}
        }
    } finally {$archive.Dispose()}
}
Push-Location -LiteralPath $work
try {
    $env:INCLUDE="$vc\include;$sdk\Include\$v\ucrt;$sdk\Include\$v\um;$sdk\Include\$v\shared;$sdk\Include\$v\winrt;$cuda\include;$cuda\extras\CUPTI\include"
    $env:LIB="$vc\lib\x64;$sdk\Lib\$v\ucrt\x64;$sdk\Lib\$v\um\x64"
    $env:PATH="$vc\bin\Hostx64\x64;$sdk\bin\$v\x64;$originalPath"
    $opt=@('/nologo','/std:c++17','/EHsc','/utf-8','/O2','/W3','/MT','/guard:cf','/Zc:__cplusplus')
    $common=@('user32.lib','kernel32.lib','advapi32.lib','gdi32.lib','d2d1.lib','dwrite.lib','windowscodecs.lib','ole32.lib')
    $libs=$common+@('ntdll.lib','cfgmgr32.lib','powrprof.lib','iphlpapi.lib','psapi.lib','shell32.lib','dwmapi.lib','wtsapi32.lib','uuid.lib','bcrypt.lib','winmm.lib','taskschd.lib','oleaut32.lib','version.lib','shlwapi.lib','xmllite.lib')
    Invoke-ScopeTool $cl ($opt+@('/DSCOPE_BUILDER',"$src\draw.cpp","$src\template.cpp",'/Fe:Builder.exe')+$common)
    Invoke-ScopeTool "$work\Builder.exe" @("$work\assets")
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    Write-ScopeArchive "$work\assets\core" "$out\CornerScope.spzip" 49 64
    Write-ScopeArchive "$work\assets\plus" "$out\CornerScope-Plus.spzip" 55 71
    $iconBytes=[IO.File]::ReadAllBytes("$work\assets\logo.png")
    $writer=[IO.BinaryWriter]::new([IO.File]::Open("$work\CornerScope.ico",[IO.FileMode]::CreateNew))
    try {
        $writer.Write([byte[]](0,0,1,0,1,0,64,64,0,0,1,0,24,0))
        $writer.Write([int]$iconBytes.Length)
        $writer.Write([int]22)
        $writer.Write($iconBytes)
    } finally {$writer.Dispose()}
    [IO.File]::Copy((Join-Path $src '..\assets\author.jpg'),(Join-Path $work 'author.jpg'),$false)
    Invoke-ScopeTool $rc @('/nologo','/fo','app.res',"$src\app.rc")
    $link=@('/link','/subsystem:windows','/DYNAMICBASE','/NXCOMPAT','/guard:cf','/OPT:REF','/OPT:ICF')
    $objects=@('draw.obj','live.obj','sensors.obj','counters.obj','pages.obj','procmgr.obj','startupmgr.obj','app.res')
    Invoke-ScopeTool $cl ($opt+@('/c',"$src\draw.cpp","$src\live.cpp","$src\sensors.cpp","$src\counters.cpp","$src\pages.cpp","$src\procmgr.cpp","$src\startupmgr.cpp"))
    Invoke-ScopeTool $cl ($opt+@("$src\main.cpp")+$objects+$libs+$link+@("/out:$out\CornerScope.exe"))
    if($BuildVerify -or $TestSeconds -gt 0) {
        # Verify must never link the production GPU power writer, even on a failing test path.
        $verifyObjects=@($objects | Where-Object { $_ -notin 'sensors.obj','procmgr.obj' }) + @('sensors_verify.obj','procmgr_verify.obj')
        Invoke-ScopeTool $cl ($opt+@('/c','/DSCOPE_VERIFY','/Fo:procmgr_verify.obj',"$src\procmgr.cpp"))
        Invoke-ScopeTool $cl ($opt+@('/c','/DSCOPE_VERIFY','/Fo:sensors_verify.obj',"$src\sensors.cpp"))
        Invoke-ScopeTool $cl ($opt+@('/DSCOPE_VERIFY','/Fo:main_verify.obj',"$src\main.cpp")+$verifyObjects+$libs+$link+@('/out:Verify.exe'))
        $pe=[Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes("$work\Verify.exe"))
        if($pe.Contains('nvmlDeviceSetPowerManagementLimit') -or $pe.Contains('ExitWindowsEx')) {
            throw 'Unsafe Verify binary. Hardware power control and OS shutdown must be absent.'
        }
    }
    if($TestSeconds -gt 0) {
        $level=@{Windows=0;Gpm=1;Full=2;Paced=3}[$TestMode]
        $test=Start-Process -FilePath "$work\Verify.exe" -ArgumentList @(('"'+$out+'\validation"'),"$TestSeconds","$level") -WindowStyle Hidden -PassThru -Wait
        if($test.ExitCode -ne 0){throw "Verification failed. Inspect $out\validation\check.txt"}
    }
    Get-ChildItem -LiteralPath $out -File | Select-Object Name,Length,FullName
} finally {
    Pop-Location
    $env:INCLUDE=$originalInclude
    $env:LIB=$originalLib
    $env:PATH=$originalPath
}

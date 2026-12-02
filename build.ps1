$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$src  = Join-Path $root 'src'
$gpp  = 'C:\mingw64\bin\g++.exe'
$wind = 'C:\mingw64\bin\windres.exe'

if (!(Test-Path $gpp)) { throw "找不到 g++：$gpp" }

$common = @(
  '-std=c++17','-O2','-DUNICODE','-D_UNICODE','-Wall','-Wextra',
  '-Wno-unused-parameter','-Wno-cast-function-type',
  '-static','-static-libgcc','-static-libstdc++'
)
$libs = @(
  '-lcomctl32','-lgdi32','-luser32','-lshell32','-lole32','-loleaut32','-luuid',
  '-ldxgi','-ldxguid','-ladvapi32','-lpowrprof','-lshlwapi','-loleacc','-ldwmapi','-lpdh','-lgdiplus'
)
$files = Get-ChildItem (Join-Path $src '*.cpp') | ForEach-Object { $_.FullName }

Write-Host '== 编译资源 =='
Push-Location $root
& $wind 'app.rc' '-O' 'coff' '-o' 'app.res.o'
if ($LASTEXITCODE -ne 0) { Pop-Location; throw 'windres 失败' }

Write-Host '== 编译 GUI 版 =='
& $gpp @common @files 'app.res.o' '-mwindows' '-o' 'WinWinSpeeder.exe' @libs
if ($LASTEXITCODE -ne 0) { Pop-Location; throw 'GUI 编译失败' }

Write-Host '== 编译命令行版 =='
& $gpp @common @files '-DSEEDTER_CONSOLE' '-o' 'seedter-cli.exe' @libs
if ($LASTEXITCODE -ne 0) { Pop-Location; throw 'CLI 编译失败' }
Pop-Location

Get-ChildItem (Join-Path $root '*.exe') | Select-Object Name, @{n='KB';e={[math]::Round($_.Length/1KB,1)}}



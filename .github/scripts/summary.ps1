# CI 摘要：本次构建用的 cl 版本（与 toolchain.ini 的 CL_VERSION 比较）和 KardsReplica.exe 的 SHA-256。
param([string]$Title = '构建结果')

$tc = @{}
Get-Content toolchain.ini | Where-Object { $_ -match '^([A-Z_]+)=(.*)$' } | ForEach-Object { $tc[$Matches[1]] = $Matches[2].Trim() }

$exe  = 'app_cpp/bin/KardsReplica.exe'
$hash = (Get-FileHash $exe -Algorithm SHA256).Hash
$cmakeCxx = Get-ChildItem build/release/CMakeFiles -Recurse -Filter CMakeCXXCompiler.cmake | Select-Object -First 1
$cl = if ($cmakeCxx -and (Get-Content $cmakeCxx.FullName -Raw) -match 'set\(CMAKE_CXX_COMPILER_VERSION "([0-9.]+)"\)') { $Matches[1] } else { '?' }
$pinned = $tc.CL_VERSION
$match  = $cl -like "$pinned*"
$note = if ($match) { "与锁定版本一致：哈希应等于本地用同版本工具链构建的 exe" } else { "与锁定版本 $pinned 不同：哈希不可与本地比对（正常，镜像版本会滞后或超前）" }

@(
  "### $Title"
  ''
  '| 项目 | 值 |'
  '| --- | --- |'
  "| 提交 | ``$env:GITHUB_SHA`` |"
  "| cl | ``$cl``（toolchain.ini 锁定 ``$pinned``） |"
  "| KardsReplica.exe 大小 | $((Get-Item $exe).Length) 字节 |"
  "| KardsReplica.exe SHA-256 | ``$hash`` |"
  ''
  $note
  ''
) | Out-File -Append -Encoding utf8 $env:GITHUB_STEP_SUMMARY
Write-Host "cl $cl (pinned $pinned) SHA256 $hash"

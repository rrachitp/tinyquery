# Downloads SQLite's full sqllogictest suite (about 1 GB, from the GitHub mirror) into .\sqllogictest
param([string]$Dest = "sqllogictest")
if (Test-Path $Dest) { Write-Host "$Dest already exists"; exit 0 }
git clone --depth 1 https://github.com/gregrahn/sqllogictest.git $Dest
if ($LASTEXITCODE -ne 0) { Write-Host "Clone failed" -ForegroundColor Red; exit 1 }
Write-Host "Done. Run:  build\Release\tinyquery-cli.exe slt (Get-ChildItem $Dest\test -Recurse -Filter *.test)" -ForegroundColor Green

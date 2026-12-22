# Build from the source library, not a previously deployed (possibly nested) copy.
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Destination)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../../resources/library')).Path
$catalog = Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $source 'teaching-catalog.json') | ConvertFrom-Json
$omitDirs = @((Join-Path $source 'library'))
$omitFiles = @('*.thumbnail.*')
foreach ($entry in $catalog.retired) {
    $path = [IO.Path]::GetFullPath((Join-Path $source $entry))
    if ($entry.EndsWith('.wgt')) { $omitDirs += $path } else { $omitFiles += $path }
}
if (Test-Path -LiteralPath (Join-Path $Destination 'library')) { throw 'Use a clean library staging directory' }
& robocopy.exe $source $Destination /E /MT:6 /R:0 /W:0 /XJ /NFL /NDL /NJS /NJH /NP /NC /NS /XD @omitDirs /XF @omitFiles | Out-Null
if ($LASTEXITCODE -gt 7) { throw 'Library copy failed' }
foreach ($entry in $catalog.retired) {
    if (Test-Path -LiteralPath (Join-Path $Destination $entry)) { throw "Retired library item: $entry" }
}
foreach ($key in $catalog.items.PSObject.Properties.Name) {
    if ($key.StartsWith('openboardtool://')) { continue }
    $staged = Join-Path $Destination $key
    if (!(Test-Path -LiteralPath $staged)) { throw "Missing library item: $key" }
    if ($key.EndsWith('.mp4') -and (Get-FileHash -LiteralPath $staged).Hash -ne (Get-FileHash -LiteralPath (Join-Path $source $key)).Hash) {
        throw "Incomplete video: $key"
    }
}
exit 0

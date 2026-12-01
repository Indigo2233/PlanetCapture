param([Parameter(Mandatory)] [string] $Url,
      [Parameter(Mandatory)] [string] $Destination,
      [Parameter(Mandatory)] [long] $Length)
$ErrorActionPreference = 'Stop'
$assetPath = [IO.Path]::GetFullPath($Destination)
$partDirectory = $assetPath + '.parts'
[IO.Directory]::CreateDirectory($partDirectory) | Out-Null
$chunkLength = 524288L
$partCount = [int][Math]::Ceiling($Length / $chunkLength)
$assetUrl = & curl.exe --silent --show-error --fail -I -L --max-time 30 -w '%{url_effective}' $Url -o NUL
if ($LASTEXITCODE -ne 0) { throw 'Unable to resolve asset URL' }
0..($partCount - 1) | ForEach-Object -Parallel {
    $index = $_
    $start = $index * $using:chunkLength
    $end = [Math]::Min($using:Length - 1, $start + $using:chunkLength - 1)
    $part = Join-Path $using:partDirectory ('{0:D4}.part' -f $index)
    $expectedLength = $end - $start + 1
    if (!(Test-Path -LiteralPath $part) -or (Get-Item -LiteralPath $part).Length -ne $expectedLength) {
        & curl.exe --silent --show-error --fail -L --retry 2 --max-time 45 --range "$start-$end" $using:assetUrl -o $part
        if ($LASTEXITCODE -ne 0 -or (Get-Item -LiteralPath $part).Length -ne $expectedLength) {
            throw "Incomplete range $index"
        }
    }
} -ThrottleLimit 8
$outputStream = [IO.File]::Create($assetPath)
try {
    for ($index = 0; $index -lt $partCount; ++$index) {
        $part = Join-Path $partDirectory ('{0:D4}.part' -f $index)
        $inputStream = [IO.File]::OpenRead($part)
        try { $inputStream.CopyTo($outputStream) } finally { $inputStream.Dispose() }
    }
} finally { $outputStream.Dispose() }
if ((Get-Item -LiteralPath $assetPath).Length -ne $Length) { throw 'Asset length mismatch' }
Write-Output "Downloaded verified length $Length to $assetPath"

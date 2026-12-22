# Zips the files of a list ("full path<TAB>name in the zip", an empty full path = an empty folder) with .NET.
# Used by MakeDistZips.py. Linux programs keep no exec bit here: arena-install.sh sets it after unzipping.
param([Parameter(Mandatory = $true)][string]$List, [Parameter(Mandatory = $true)][string]$Zip)
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$Archive = [System.IO.Compression.ZipFile]::Open($Zip, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($Line in [System.IO.File]::ReadAllLines($List)) {
        $Parts = $Line.Split("`t")
        if ($Parts.Count -lt 2) { continue }
        if ($Parts[0] -eq "") { [void]$Archive.CreateEntry($Parts[1]) }
        else { [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($Archive, $Parts[0], $Parts[1], [System.IO.Compression.CompressionLevel]::Optimal) }
    }
}
finally { $Archive.Dispose() }

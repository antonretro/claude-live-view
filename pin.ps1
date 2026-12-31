# Puts Claude Live View on the desktop and in the Start menu.
$exe = Join-Path $PSScriptRoot 'ClaudeLiveView.exe'
$sh = New-Object -ComObject WScript.Shell
foreach ($place in 'Desktop', 'Programs') {
    $file = Join-Path ([Environment]::GetFolderPath($place)) 'Claude Live View.lnk'
    $l = $sh.CreateShortcut($file)
    $l.TargetPath = $exe
    $l.WorkingDirectory = $PSScriptRoot
    $l.IconLocation = "$exe,0"
    $l.Description = 'Shows live what Claude is doing and making'
    $l.Save()
    "$file : $(Test-Path $file)"
}

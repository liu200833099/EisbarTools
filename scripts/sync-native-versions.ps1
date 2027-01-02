# Sync only the main crate in each lockfile. Validate every field before writing.
[CmdletBinding()]
param([Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version)
$ErrorActionPreference = 'Stop'
$src = Join-Path $PSScriptRoot '../src'
$numeric = $Version.Replace('.', ',') + ',0'
$updates = @{}

function Set-NativeVersionField([string]$Path, [string]$Pattern, [string]$Value) {
    $text = if ($updates.ContainsKey($Path)) { $updates[$Path] } else { [IO.File]::ReadAllText($Path) }
    $field = [regex]::new($Pattern)
    if ($field.Matches($text).Count -ne 1) { throw "Expected a single version field in $Path ($Pattern)" }
    $updates[$Path] = $field.Replace($text, '${1}' + $Value)
}

foreach ($component in 'viewer', 'window_kit', 'clipboard_ui') {
    $dir = Join-Path $src $component
    $crate = if ($component -eq 'viewer') { 'tools3000_picasa_viewer' } else { "tools3000_$component" }
    $versionField = '(?m)(^name\s*=\s*"' + $crate + '"\r?\nversion\s*=\s*")\d+\.\d+\.\d+(?=")'
    foreach ($file in 'Cargo.toml', 'Cargo.lock') {
        Set-NativeVersionField (Join-Path $dir $file) $versionField $Version
    }
    $rc = Join-Path $dir "$component.rc"
    foreach ($key in 'FILEVERSION', 'PRODUCTVERSION') {
        Set-NativeVersionField $rc ('(?m)(^\s*' + $key + '\s+)\d+,\d+,\d+,\d+') $numeric
    }
    Set-NativeVersionField $rc '(VALUE\s+"FileVersion"\s*,\s*")[^"]+' "$Version.0"
    Set-NativeVersionField $rc '(VALUE\s+"ProductVersion"\s*,\s*")[^"]+' $Version
    if ($component -ne 'clipboard_ui') {
        $manifest = Join-Path $dir "$component.manifest"
        Set-NativeVersionField $manifest '(<assemblyIdentity\s+version=")[^"]+(?="[^>]*name="Yy1\.Tools3000\.)' "$Version.0"
    }
}

foreach ($item in $updates.GetEnumerator()) {
    if ([IO.File]::ReadAllText($item.Key) -cne $item.Value) {
        [IO.File]::WriteAllText($item.Key, $item.Value, [Text.UTF8Encoding]::new($false))
    }
}

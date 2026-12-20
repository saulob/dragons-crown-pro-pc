# Release signing preflight, shared by the Android build scripts. Dot-sourced after _common.ps1 and _android_package.ps1.
# No function here returns or prints a password.

$script:ReleaseSigningPrefix = 'dcp'
$script:ReleaseSigningNames = @('ReleaseStoreFile', 'ReleaseStorePassword', 'ReleaseKeyAlias', 'ReleaseKeyPassword' |
    ForEach-Object { "$($script:ReleaseSigningPrefix)$_" })
$script:KeytoolTimeoutSeconds = 60

function Get-JavaMajor([string]$Java) {
    $ErrorActionPreference = 'Continue'
    $text = (& $Java -version 2>&1 | Out-String)
    if ($text -match 'version "(\d+)') { return [int]$Matches[1] }
    return 0
}

function Get-Java {
    $candidates = @()
    if ($env:JAVA_HOME) { $candidates += (Join-Path $env:JAVA_HOME 'bin\java.exe') }
    $onPath = Get-Command java -ErrorAction SilentlyContinue
    if ($onPath) { $candidates += $onPath.Source }
    foreach ($root in @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ }) {
        foreach ($pattern in @('Microsoft\jdk-*', 'Eclipse Adoptium\jdk-*', 'Java\jdk-*', 'Android\Android Studio\jbr')) {
            $candidates += @(Get-ChildItem -Path (Join-Path $root $pattern) -Directory -ErrorAction SilentlyContinue |
                Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName 'bin\java.exe' })
        }
    }
    foreach ($java in $candidates) {
        if ((Test-Path -LiteralPath $java) -and (Get-JavaMajor $java) -ge 17) { return $java }
    }
    return $null
}

# The user-level gradle.properties; the repository's own never holds signing values.
function Get-GradleUserPropertiesPath {
    $gradleHome = $env:GRADLE_USER_HOME
    if (-not $gradleHome) {
        $userHome = if ($env:USERPROFILE) { $env:USERPROFILE } else { $env:HOME }
        if (-not $userHome) { return $null }
        $gradleHome = Join-Path $userHome '.gradle'
    }
    return Join-Path $gradleHome 'gradle.properties'
}

function ConvertFrom-PropertyEscapes([string]$Text) {
    [regex]::Replace($Text, '\\(u[0-9a-fA-F]{4}|.)', [Text.RegularExpressions.MatchEvaluator] {
            param($match)
            $value = $match.Groups[1].Value
            if ($value.Length -eq 5) { return [string][char][Convert]::ToInt32($value.Substring(1), 16) }
            switch -CaseSensitive ($value) { 't' { return "`t" } 'n' { return "`n" } 'r' { return "`r" } 'f' { return "`f" } }
            return $value
        })
}

# java.util.Properties rules, so that the preflight reads a file exactly as Gradle does.
function ConvertFrom-GradleProperties([string]$Text) {
    $values = New-Object 'System.Collections.Generic.Dictionary[string,string]' ([StringComparer]::Ordinal)
    $logical = ''
    foreach ($raw in $Text -split "`r`n|`r|`n") {
        $line = $raw.TrimStart(" `t`f".ToCharArray())
        if (-not $logical -and ($line -eq '' -or $line[0] -eq '#' -or $line[0] -eq '!')) { continue }
        if (([regex]::Match($line, '\\*$').Length % 2) -eq 1) { $logical += $line.Substring(0, $line.Length - 1); continue }
        $logical += $line
        $match = [regex]::Match($logical, '(?s)^((?:\\.|[^\\=: \t\f])*)[ \t\f]*[=:]?[ \t\f]*(.*)$')
        if ($match.Success) { $values[(ConvertFrom-PropertyEscapes $match.Groups[1].Value)] = ConvertFrom-PropertyEscapes $match.Groups[2].Value }
        $logical = ''
    }
    return $values
}

# The four properties as Gradle resolves them: ORG_GRADLE_PROJECT_<name> overrides the user's gradle.properties.
function Get-ReleaseSigningSettings([string]$PropertiesPath) {
    $file = $null
    if ($PropertiesPath -and (Test-Path -LiteralPath $PropertiesPath -PathType Leaf)) {
        # Not ReadAllText: it drops a byte order mark that Gradle would read.
        $file = ConvertFrom-GradleProperties ([Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($PropertiesPath)))
    }
    $settings = @{ Values = @{}; Sources = @{}; HasByteOrderMark = $false }
    if ($file) { $settings.HasByteOrderMark = @($file.Keys | Where-Object { $_.StartsWith([string][char]0xEF) }).Count -gt 0 }
    foreach ($name in $script:ReleaseSigningNames) {
        $value = [Environment]::GetEnvironmentVariable("ORG_GRADLE_PROJECT_$name")
        $source = 'environment'
        if (-not $value -and $file -and $file.ContainsKey($name)) { $value = $file[$name]; $source = 'user gradle.properties' }
        if ($value) { $settings.Values[$name] = $value; $settings.Sources[$name] = $source }
    }
    return $settings
}

# $null when all four are present and the keystore is a file outside the repository, else what is wrong.
function Get-ReleaseSigningError($Settings, [string]$RepositoryRoot) {
    $missing = @($script:ReleaseSigningNames | Where-Object { -not $Settings.Values.ContainsKey($_) })
    if ($missing.Count) {
        $hint = if ($Settings.HasByteOrderMark) { ' (the user gradle.properties starts with a UTF-8 byte order mark, which Gradle reads as part of the first name; save it without one)' } else { '' }
        $what = if ($missing.Count -eq $script:ReleaseSigningNames.Count) { 'release signing is not configured' } else { 'release signing is only partly configured' }
        if (-not $hint -and $missing.Count -eq $script:ReleaseSigningNames.Count) { $hint = ' (variables set in another window do not reach this one)' }
        return "$what; missing: $($missing -join ', ')$hint. Set them in $(Get-GradleUserPropertiesPath) or as ORG_GRADLE_PROJECT_<name> environment variables (docs\ANDROID_BUILD.md)"
    }
    $store = $Settings.Values["$($script:ReleaseSigningPrefix)ReleaseStoreFile"]
    if (-not [IO.Path]::IsPathRooted($store)) { return "$($script:ReleaseSigningPrefix)ReleaseStoreFile must be an absolute path" }
    if (-not (Test-Path -LiteralPath $store -PathType Leaf)) {
        return "$($script:ReleaseSigningPrefix)ReleaseStoreFile does not name an existing keystore file (in a .properties file write the path with / or \\)"
    }
    $root = [IO.Path]::GetFullPath($RepositoryRoot).TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
    if ([IO.Path]::GetFullPath($store).StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { return 'the release keystore must be kept outside the repository' }
    return $null
}

function Get-PemSha256([string[]]$Lines) {
    $match = [regex]::Match(($Lines -join "`n"), '(?s)-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----')
    if (-not $match.Success) { return $null }
    return Get-BytesSha256 ([Convert]::FromBase64String(($match.Groups[1].Value -replace '\s', '')))
}

# Checks with keytool, before any compilation, that the passwords open the key and that its certificate is the pinned one.
# $Keytool takes the argument list and returns ExitCode, TimedOut and Lines; passwords reach it only through the environment.
function Get-KeystoreError($Settings, [string]$PinnedDigest, [scriptblock]$Keytool) {
    $prefix = $script:ReleaseSigningPrefix
    if (-not $PinnedDigest) { return 'no release certificate is pinned in android\release-certificate.txt' }
    $common = @('-J-Duser.language=en', '-keystore', $Settings.Values["${prefix}ReleaseStoreFile"],
        '-alias', $Settings.Values["${prefix}ReleaseKeyAlias"], '-storepass:env', 'DCP_KEYTOOL_STOREPASS')
    $saved = @{ DCP_KEYTOOL_STOREPASS = $env:DCP_KEYTOOL_STOREPASS; DCP_KEYTOOL_KEYPASS = $env:DCP_KEYTOOL_KEYPASS }
    try {
        $env:DCP_KEYTOOL_STOREPASS = $Settings.Values["${prefix}ReleaseStorePassword"]
        $env:DCP_KEYTOOL_KEYPASS = $Settings.Values["${prefix}ReleaseKeyPassword"]
        $export = & $Keytool (@('-exportcert', '-rfc') + $common)
        if ($export.TimedOut) { return "keytool did not finish within $($script:KeytoolTimeoutSeconds) s" }
        if ($export.ExitCode -ne 0) {
            $text = $export.Lines -join "`n"
            if ($text -match 'password was incorrect|tampered with') { return "${prefix}ReleaseStorePassword does not open the keystore" }
            if ($text -match 'does not exist') { return "the keystore has no entry named by ${prefix}ReleaseKeyAlias" }
            return 'keytool could not read the keystore'
        }
        $digest = Get-PemSha256 $export.Lines
        if (-not $digest) { return 'keytool exported no certificate' }
        if ($digest -ne $PinnedDigest.ToLowerInvariant()) {
            return "the keystore's certificate is $digest, not the pinned release certificate $PinnedDigest; Android would refuse the APK as an update"
        }
        # A certificate request needs the private key: it proves the key password without writing anything.
        $request = & $Keytool (@('-certreq') + $common + @('-keypass:env', 'DCP_KEYTOOL_KEYPASS'))
        if ($request.TimedOut) { return "keytool did not finish within $($script:KeytoolTimeoutSeconds) s" }
        if (($request.Lines -join "`n") -match 'Ignoring user-specified -keypass') {
            if ($env:DCP_KEYTOOL_KEYPASS -cne $env:DCP_KEYTOOL_STOREPASS) { return "a PKCS12 keystore needs ${prefix}ReleaseKeyPassword equal to ${prefix}ReleaseStorePassword" }
        }
        if ($request.ExitCode -ne 0) { return "${prefix}ReleaseKeyPassword does not open the private key" }
        return $null
    } finally {
        foreach ($name in $saved.Keys) {
            if ($null -eq $saved[$name]) { Remove-Item "env:$name" -ErrorAction SilentlyContinue } else { Set-Item "env:$name" $saved[$name] }
        }
    }
}

# The whole preflight: $null and the sources used, or what is wrong.
function Test-ReleaseSigning([string]$RepositoryRoot, [string]$Java, [scriptblock]$Keytool) {
    $settings = Get-ReleaseSigningSettings (Get-GradleUserPropertiesPath)
    $problem = Get-ReleaseSigningError $settings $RepositoryRoot
    if (-not $problem) {
        if (-not $Keytool) {
            if (-not $Java) { return [pscustomobject]@{ Error = 'a JDK 17 or newer is needed to check the keystore'; Sources = '' } }
            $keytoolPath = Join-Path (Split-Path $Java -Parent) 'keytool.exe'
            $Keytool = { param($arguments) Invoke-BoundedProcess $keytoolPath $arguments $script:KeytoolTimeoutSeconds }
        }
        $pin = Read-ReleaseCertificatePin (Join-Path $RepositoryRoot 'android\release-certificate.txt')
        $problem = Get-KeystoreError $settings $pin $Keytool
    }
    return [pscustomobject]@{ Error = $problem; Sources = (@($settings.Sources.Values | Sort-Object -Unique) -join ' and ') }
}

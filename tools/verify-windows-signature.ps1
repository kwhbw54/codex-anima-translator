param([Parameter(Mandatory)][string]$Path, [Parameter(Mandatory)][string]$ExpectedSigner)
$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($ExpectedSigner)) { throw 'ExpectedSigner is required' }
$sig = Get-AuthenticodeSignature -LiteralPath $Path
if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -cne $ExpectedSigner -or !$sig.TimeStamperCertificate) {
    throw "Invalid, unexpected or untimestamped Authenticode signature: $Path"
}

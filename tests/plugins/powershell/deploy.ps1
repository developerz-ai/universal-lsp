#!/usr/bin/env pwsh
# Deploys the service to a target environment.
param(
    [string]$Environment = "staging"
)

. ./lib/common.ps1
Import-Module ./modules/Release.psm1

$ApiToken = $env:DEPLOY_TOKEN

class Release {
    [string]$Version

    Release([string]$version) {
        $this.Version = $version
    }

    [string] Tag() {
        return "v$($this.Version)"
    }
}

function Get-ReleaseTag {
    param([string]$Version)
    $release = [Release]::new($Version)
    return $release.Tag()
}

filter Select-Healthy {
    if ($_.Status -eq "ok") { $_ }
}

function Invoke-Deploy {
    $tag = Get-ReleaseTag -Version "1.2.0"
    Write-Host "Deploying $tag to $Environment"
    Publish-Release -Tag $tag -Token $ApiToken
}

Invoke-Deploy

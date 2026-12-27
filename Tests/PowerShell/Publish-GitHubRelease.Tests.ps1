# Load the production functions while the script's direct-execution guard prevents an actual publication attempt.
$scriptPath = Join-Path $PSScriptRoot "../../.github/scripts/Publish-GitHubRelease.ps1"
. $scriptPath

Describe "Publish-GitHubRelease" {
    BeforeEach {
        $env:GH_TOKEN = "test-token"
        $env:GITHUB_STEP_SUMMARY = ""
        $archives = @(
            "OIViewer-windows-runtime.7z",
            "OIViewer-linux-glibc-runtime.7z",
            "OIViewer-linux-musl-runtime.7z",
            "OIViewer-windows_symbols.7z",
            "OIViewer-linux-glibc_symbols.7z",
            "OIViewer-linux-musl_symbols.7z",
            "OIV-WLX-windows-runtime.zip",
            "OIV-WLX-windows_symbols.7z",
            "OIV-WLX-linux-glibc-runtime.7z",
            "OIV-WLX-linux-glibc_symbols.7z",
            "OIV-WLX-linux-musl-runtime.7z",
            "OIV-WLX-linux-musl_symbols.7z"
        )
    }

    Context "GitHub CLI failures" {
        It "returns null only for an allowed HTTP 404" {
            Mock Invoke-GhNative {
                [PSCustomObject]@{ ExitCode = 1; Output = "gh: Not Found (HTTP 404)" }
            }

            Invoke-Gh -Arguments @("api", "missing") -AllowNotFound | Should BeNullOrEmpty
        }

        It "throws for non-404 API failures" {
            Mock Invoke-GhNative {
                [PSCustomObject]@{ ExitCode = 1; Output = "gh: API rate limit exceeded (HTTP 403)" }
            }

            { Invoke-Gh -Arguments @("api", "forbidden") -AllowNotFound } | Should Throw "HTTP 403"
        }
    }

    Context "tag validation" {
        It "resolves annotated tags to their commit" {
            Mock Invoke-Gh {
                param($Arguments)
                # The first lookup returns an annotated tag object; the second returns its peeled commit.
                if ($Arguments[1] -like "*/git/ref/tags/*") {
                    return '{"object":{"type":"tag","sha":"tag-object"}}'
                }
                return '{"object":{"type":"commit","sha":"commit-sha"}}'
            }

            Get-TagCommitSha -Repository "owner/repository" -Tag "OIV-1.2.3" | Should Be "commit-sha"
            Assert-MockCalled Invoke-Gh 2
        }

        It "stops before mutation when the tag targets another commit" {
            Mock Get-TagCommitSha { "other-sha" }
            # These fail loudly if publication proceeds past the immutable-tag guard.
            Mock Get-GitHubRelease { throw "Release lookup must not run." }
            Mock Invoke-Gh { throw "GitHub mutation must not run." }

            {
                Invoke-ReleasePublication -Repository "owner/repository" -Tag "OIV-1.2.3" `
                    -TargetSha "expected-sha" -Title "OIV-1.2.3" -Prerelease $false `
                    -Archives $archives
            } | Should Throw "already targets"
            Assert-MockCalled Invoke-Gh 0 -ParameterFilter { $Arguments[0] -eq "release" }
        }

        It "moves a mutable tag after replacement assets upload" {
            Mock Get-TagCommitSha { "old-sha" }
            Mock Get-GitHubRelease {
                # The original rolling snapshot may predate prerelease marking.
                [PSCustomObject]@{ isPrerelease = $false; assets = @() }
            }
            Mock Invoke-Gh {}
            Mock Set-TagCommitSha {}

            Invoke-ReleasePublication -Repository "owner/repository" -Tag "snapshot" `
                -TargetSha "new-sha" -Title "OIV-1.2.3.4" -Prerelease $true -MutableTag $true `
                -Archives $archives

            Assert-MockCalled Invoke-Gh 1 -ParameterFilter {
                $Arguments[1] -eq "upload" -and
                $Arguments -contains "OIViewer-windows-runtime.7z" -and
                $Arguments -contains "OIViewer-linux-glibc-runtime.7z" -and
                $Arguments -contains "OIViewer-linux-musl-runtime.7z" -and
                $Arguments -contains "OIV-WLX-windows-runtime.zip" -and
                $Arguments -contains "OIViewer-windows_symbols.7z" -and
                $Arguments -contains "OIViewer-linux-glibc_symbols.7z" -and
                $Arguments -contains "OIViewer-linux-musl_symbols.7z" -and
                $Arguments -contains "OIV-WLX-windows_symbols.7z" -and
                $Arguments -contains "OIV-WLX-linux-glibc-runtime.7z" -and
                $Arguments -contains "OIV-WLX-linux-glibc_symbols.7z" -and
                $Arguments -contains "OIV-WLX-linux-musl-runtime.7z" -and
                $Arguments -contains "OIV-WLX-linux-musl_symbols.7z"
            }
            Assert-MockCalled Set-TagCommitSha 1 -Scope It -ParameterFilter {
                $Tag -eq "snapshot" -and $TargetSha -eq "new-sha"
            }
            Assert-MockCalled Invoke-Gh 1 -Scope It -ParameterFilter {
                $Arguments[1] -eq "edit" -and $Arguments -contains "--prerelease"
            }
        }

        It "does not move a mutable tag when replacement upload fails" {
            Mock Get-TagCommitSha { "old-sha" }
            Mock Get-GitHubRelease {
                [PSCustomObject]@{ isPrerelease = $true; assets = @() }
            }
            Mock Invoke-Gh {
                param($Arguments)
                if ($Arguments[1] -eq "upload") {
                    throw "upload failed"
                }
            }
            Mock Set-TagCommitSha {}

            {
                Invoke-ReleasePublication -Repository "owner/repository" -Tag "snapshot" `
                    -TargetSha "new-sha" -Title "OIV-1.2.3.4" -Prerelease $true -MutableTag $true `
                    -Archives $archives
            } | Should Throw "upload failed"
            Assert-MockCalled Set-TagCommitSha 0 -Scope It
        }
    }

    Context "tag mutation" {
        It "force-updates an existing tag reference" {
            Mock Invoke-Gh {}

            Set-TagCommitSha -Repository "owner/repository" -Tag "snapshot" `
                -TargetSha "new-sha"

            Assert-MockCalled Invoke-Gh 1 -Scope It -ParameterFilter {
                $Arguments[0] -eq "api" -and
                $Arguments -contains "PATCH" -and
                $Arguments -contains "repos/owner/repository/git/refs/tags/snapshot" -and
                $Arguments -contains "sha=new-sha" -and
                $Arguments -contains "force=true"
            }
        }
    }

    Context "release lookup" {
        It "returns null when the release tag is absent" {
            Mock Invoke-Gh { $null }

            Get-GitHubRelease -Repository "owner/repository" -Tag "OIV-1.2.3" | Should BeNullOrEmpty
        }

        It "normalizes the REST release response" {
            Mock Invoke-Gh {
                '{"prerelease":true,"assets":[{"name":"runtime.7z"}]}'
            }

            $release = Get-GitHubRelease -Repository "owner/repository" -Tag "OIV-1.2.3"
            $release.isPrerelease | Should Be $true
            $release.assets.Count | Should Be 1
            $release.assets[0].name | Should Be "runtime.7z"
        }
    }

    Context "release creation" {
        It "creates a new snapshot release at the requested commit" {
            Mock Get-TagCommitSha { $null }
            Mock Get-GitHubRelease { $null }
            Mock Invoke-Gh {}

            Invoke-ReleasePublication -Repository "owner/repository" -Tag "snapshot" `
                -TargetSha "new-sha" -Title "OIV-1.2.3.4" -Prerelease $true -MutableTag $true `
                -Archives $archives

            Assert-MockCalled Invoke-Gh 1 -ParameterFilter {
                $Arguments[1] -eq "create" -and
                $Arguments -contains "--target" -and
                $Arguments -contains "new-sha" -and
                $Arguments -contains "--prerelease"
            }
        }
    }

    Context "asset replacement" {
        BeforeEach {
            Mock Get-TagCommitSha { "expected-sha" }
            Mock Get-GitHubRelease {
                [PSCustomObject]@{
                    isPrerelease = $false
                    assets = @(
                        [PSCustomObject]@{ name = "OIViewer-windows-runtime.7z" },
                        [PSCustomObject]@{ name = "OIViewer-linux-glibc-runtime.7z" },
                        [PSCustomObject]@{ name = "OIViewer-linux-musl-runtime.7z" },
                        [PSCustomObject]@{ name = "OIV-WLX-windows-runtime.zip" },
                        [PSCustomObject]@{ name = "OIViewer-windows_symbols.7z" },
                        [PSCustomObject]@{ name = "OIViewer-linux-glibc_symbols.7z" },
                        [PSCustomObject]@{ name = "OIViewer-linux-musl_symbols.7z" },
                        [PSCustomObject]@{ name = "OIV-WLX-windows_symbols.7z" },
                        [PSCustomObject]@{ name = "OIV-WLX-linux-glibc-runtime.7z" },
                        [PSCustomObject]@{ name = "OIV-WLX-linux-glibc_symbols.7z" },
                        [PSCustomObject]@{ name = "OIV-WLX-linux-musl-runtime.7z" },
                        [PSCustomObject]@{ name = "OIV-WLX-linux-musl_symbols.7z" },
                        [PSCustomObject]@{ name = "obsolete.7z" }
                    )
                }
            }
        }

        It "does not edit or delete assets when upload fails" {
            Mock Invoke-Gh {
                param($Arguments)
                if ($Arguments[1] -eq "upload") {
                    throw "upload failed"
                }
            }

            {
                Invoke-ReleasePublication -Repository "owner/repository" -Tag "OIV-1.2.3" `
                    -TargetSha "expected-sha" -Title "OIV-1.2.3" -Prerelease $false `
                    -Archives $archives
            } | Should Throw "upload failed"
            # Upload failure must leave the existing release metadata and asset set untouched.
            Assert-MockCalled Invoke-Gh 0 -ParameterFilter { $Arguments[1] -eq "edit" }
            Assert-MockCalled Invoke-Gh 0 -ParameterFilter { $Arguments[1] -eq "delete-asset" }
        }

        It "removes only obsolete assets after successful upload" {
            Mock Invoke-Gh {}

            Invoke-ReleasePublication -Repository "owner/repository" -Tag "OIV-1.2.3" `
                -TargetSha "expected-sha" -Title "OIV-1.2.3" -Prerelease $false `
                -Archives $archives

            Assert-MockCalled Invoke-Gh 1 -ParameterFilter { $Arguments[1] -eq "upload" }
            Assert-MockCalled Invoke-Gh 1 -ParameterFilter {
                $Arguments[1] -eq "delete-asset" -and $Arguments[3] -eq "obsolete.7z"
            }
            # Assets replaced through --clobber are expected and must not be removed by stale-asset cleanup.
            Assert-MockCalled Invoke-Gh 0 -ParameterFilter {
                $Arguments[1] -eq "delete-asset" -and $Arguments[3] -in @(
                    "OIViewer-windows-runtime.7z", "OIViewer-linux-glibc-runtime.7z",
                    "OIViewer-linux-musl-runtime.7z", "OIV-WLX-windows-runtime.zip",
                    "OIViewer-windows_symbols.7z", "OIViewer-linux-glibc_symbols.7z",
                    "OIViewer-linux-musl_symbols.7z", "OIV-WLX-windows_symbols.7z",
                    "OIV-WLX-linux-glibc-runtime.7z", "OIV-WLX-linux-glibc_symbols.7z",
                    "OIV-WLX-linux-musl-runtime.7z", "OIV-WLX-linux-musl_symbols.7z"
                )
            }
        }
    }
}

Describe "Release package selection" {
    BeforeEach {
        $directory = Join-Path $TestDrive "packages"
        New-Item -ItemType Directory -Path $directory -Force | Out-Null
        Get-ChildItem -LiteralPath $directory -File | Remove-Item
    }

    function New-TestPackageSet {
        param([string]$Version)
        $isSnapshot = $Version -match '-[0-9a-f]+$'
        $windowsToolchain = if ($isSnapshot) { "-LLVM" } else { "" }
        $muslToolchain = if ($isSnapshot) { "-GCC" } else { "" }
        $names = @(
            "OIV-$Version-Windows-x64$windowsToolchain.7z",
            "OIV-$Version-linux-x64-glibc$windowsToolchain.7z",
            "OIV-$Version-linux-x64-musl$muslToolchain.7z",
            "OIV-$Version-Windows-x64${windowsToolchain}_symbols.7z",
            "OIV-$Version-linux-x64-glibc${windowsToolchain}_symbols.7z",
            "OIV-$Version-linux-x64-musl${muslToolchain}_symbols.7z",
            "OIV-$Version-Windows-WLX-x64${windowsToolchain}_symbols.7z",
            "OIV-$Version-Windows-WLX-x64$windowsToolchain.zip",
            "OIV-$Version-linux-x64-glibc$windowsToolchain.AppImage",
            "OIV-$Version-linux-x64-musl$muslToolchain.AppImage"
        )
        foreach ($name in $names) {
            New-Item -ItemType File -Path (Join-Path $directory $name) | Out-Null
        }
    }

    It "selects eight separate official-release archives" {
        New-TestPackageSet "1.2.3"
        $packages = Get-ReleasePackageSet -Directory $directory -OfficialRelease $true
        $packages.ReleaseTitle | Should Be "OIV-1.2.3"
        $packages.ReleaseTag | Should Be "OIV-1.2.3"
        $packages.Prerelease | Should Be $false
        Split-Path $packages.WindowsRuntimeArchivePath -Leaf | Should Be "OIV-1.2.3-Windows-x64.7z"
        Split-Path $packages.WindowsWlxArchivePath -Leaf | Should Be "OIV-1.2.3-Windows-WLX-x64.zip"
        $packages.WindowsRuntimeArchivePath | Should Not Be $packages.WindowsWlxArchivePath
        Split-Path $packages.LinuxGlibcArchivePath -Leaf | Should Be "OIV-1.2.3-linux-x64-glibc.7z"
        Split-Path $packages.LinuxMuslArchivePath -Leaf | Should Be "OIV-1.2.3-linux-x64-musl.7z"
        Split-Path $packages.WindowsSymbolsArchivePath -Leaf | Should Be "OIV-1.2.3-Windows-x64_symbols.7z"
        Split-Path $packages.LinuxGlibcSymbolsArchivePath -Leaf | Should Be "OIV-1.2.3-linux-x64-glibc_symbols.7z"
        Split-Path $packages.LinuxMuslSymbolsArchivePath -Leaf | Should Be "OIV-1.2.3-linux-x64-musl_symbols.7z"
        Split-Path $packages.WindowsWlxSymbolsArchivePath -Leaf | Should Be "OIV-1.2.3-Windows-WLX-x64_symbols.7z"
    }

    It "keeps snapshot version and rolling tag behavior" {
        New-TestPackageSet "1.2.3.45-deadbeef"
        $packages = Get-ReleasePackageSet -Directory $directory -OfficialRelease $false
        $packages.ReleaseTitle | Should Be "OIV-1.2.3.45"
        $packages.ReleaseTag | Should Be "snapshot"
        $packages.Prerelease | Should Be $true
    }

    It "rejects a missing WLX package" {
        New-TestPackageSet "1.2.3"
        Remove-Item -LiteralPath (Join-Path $directory "OIV-1.2.3-Windows-WLX-x64.zip")
        { Get-ReleasePackageSet -Directory $directory -OfficialRelease $true } | Should Throw "Windows WLX archive, found 0"
    }

    It "rejects a missing WLX symbols package" {
        New-TestPackageSet "1.2.3"
        Remove-Item -LiteralPath (Join-Path $directory "OIV-1.2.3-Windows-WLX-x64_symbols.7z")
        { Get-ReleasePackageSet -Directory $directory -OfficialRelease $true } | Should Throw "Windows WLX symbols archive, found 0"
    }

    It "rejects duplicate WLX packages" {
        New-TestPackageSet "1.2.3"
        New-Item -ItemType File -Path (Join-Path $directory "OIV-1.2.3-Windows-WLX-x64-VC.zip") | Out-Null
        { Get-ReleasePackageSet -Directory $directory -OfficialRelease $true } | Should Throw "Windows WLX archive, found 2"
    }

    It "rejects mismatched WLX versions" {
        New-TestPackageSet "1.2.3"
        Rename-Item -LiteralPath (Join-Path $directory "OIV-1.2.3-Windows-WLX-x64.zip") -NewName "OIV-1.2.4-Windows-WLX-x64.zip"
        { Get-ReleasePackageSet -Directory $directory -OfficialRelease $true } | Should Throw "versions do not match"
    }

    It "rejects snapshot names in official-release mode" {
        New-TestPackageSet "1.2.3.45-deadbeef"
        { Get-ReleasePackageSet -Directory $directory -OfficialRelease $true } | Should Throw "selected release mode"
    }

    It "rejects missing standalone packages" {
        New-TestPackageSet "1.2.3"
        Remove-Item -LiteralPath (Join-Path $directory "OIV-1.2.3-linux-x64-glibc.7z")
        { Get-ReleasePackageSet -Directory $directory -OfficialRelease $true } | Should Throw "Linux glibc runtime archive, found 0"
    }

    It "rejects a missing musl package" {
        New-TestPackageSet "1.2.3"
        Remove-Item -LiteralPath (Join-Path $directory "OIV-1.2.3-linux-x64-musl.7z")
        { Get-ReleasePackageSet -Directory $directory -OfficialRelease $true } | Should Throw "Linux musl runtime archive, found 0"
    }
}

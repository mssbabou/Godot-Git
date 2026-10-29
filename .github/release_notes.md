## Downloads

Every zip is the same addon (`addons/godot_git/`) and differs only in which native libraries it bundles.

| Zip | Libraries | Notes |
|---|---|---|
| [godot_git-{version}.zip](https://github.com/mssbabou/Godot-Git/releases/download/{version}/godot_git-{version}.zip) | none | **Recommended.** Each machine downloads only its own library when enabled, verified against the manifest. No binaries tracked in git |
| [godot_git-{version}-offline.zip](https://github.com/mssbabou/Godot-Git/releases/download/{version}/godot_git-{version}-offline.zip) | all | Every platform's library bundled (~7 MB, all tracked in git when committed). Never downloads anything, works without internet. Same as the Asset Store |
| [godot_git-{version}-windows-x86_64.zip](https://github.com/mssbabou/Godot-Git/releases/download/{version}/godot_git-{version}-windows-x86_64.zip) | Windows x86_64 | |
| [godot_git-{version}-windows-arm64.zip](https://github.com/mssbabou/Godot-Git/releases/download/{version}/godot_git-{version}-windows-arm64.zip) | Windows arm64 | |
| [godot_git-{version}-linux-x86_64.zip](https://github.com/mssbabou/Godot-Git/releases/download/{version}/godot_git-{version}-linux-x86_64.zip) | Linux x86_64 | glibc 2.34+ |
| [godot_git-{version}-linux-arm64.zip](https://github.com/mssbabou/Godot-Git/releases/download/{version}/godot_git-{version}-linux-arm64.zip) | Linux arm64 | glibc 2.34+ |
| [godot_git-{version}-macos.zip](https://github.com/mssbabou/Godot-Git/releases/download/{version}/godot_git-{version}-macos.zip) | macOS universal | 10.13+ (Intel), 11.0+ (Apple Silicon) |

Requires Godot 4.7+. Verify with `sha256sum -c SHA256SUMS --ignore-missing` (zips, and libraries in an installed addon) or `gh attestation verify <zip> --repo mssbabou/Godot-Git`.

---

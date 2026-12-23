# Homebrew Cask template for Clack (macOS Apple Silicon).
# Publish to a tap repo (e.g. github.com/gnatal/homebrew-tap as Casks/clack.rb)
# so users can install with:
#   brew install --cask gnatal/tap/clack
#
# Update `version` and `sha256` from the GitHub Release asset
# Clack-<version>-macos-arm64.dmg on each release.

cask "clack" do
  arch arm: "arm64"

  version "0.1.0"
  sha256 :no_check # Replace with `shasum -a 256 Clack-<version>-macos-arm64.dmg`

  url "https://github.com/gnatal/Clack/releases/download/v#{version}/Clack-#{version}-macos-#{arch}.dmg"
  name "Clack"
  desc "Native C11 + SDL3 desktop team chat client with zero-knowledge E2EE and VS Code themes"
  homepage "https://gnatal.github.io/Clack/"

  depends_on macos: ">= :sequoia"
  depends_on arch: :arm64

  app "Clack.app"

  zap trash: [
    "~/Library/Application Support/clack",
    "~/Library/Caches/clack",
    "~/Library/Preferences/dev.clack.Clack.plist",
  ]
end

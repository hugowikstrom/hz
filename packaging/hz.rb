# SPDX-License-Identifier: GPL-2.0-only
# Homebrew formula for the portable hz. Install from a local clone:
#   brew install --formula packaging/hz.rb
class Hz < Formula
  desc "hyperZip (hz) - content-aware archiver, portable pure-Python edition"
  homepage "https://nattviken.com/en/projects/hz/"
  url "https://nattviken.com/filer/hz/hz-2.3-macos.tar.gz"
  sha256 "9a1eeef80a3be1efe3bd151d1d3bfe5665a4fb1c578a6d0693eeb1c12c23fa18"
  license "GPL-2.0-only"

  depends_on "python@3.12"

  def install
    bin.install "hz"
  end

  test do
    (testpath/"t/f.txt").write "hello hz"
    system bin/"hz", "pack", testpath/"t", testpath/"a.hz"
    system bin/"hz", "test", testpath/"a.hz"
  end
end

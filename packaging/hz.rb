# SPDX-License-Identifier: GPL-2.0-only
# Homebrew formula for the portable hz. Install from a local clone:
#   brew install --formula packaging/hz.rb
class Hz < Formula
  desc "hyperZip (hz) - content-aware archiver, portable pure-Python edition"
  homepage "https://nattviken.com/en/projects/hz/"
  url "https://nattviken.com/filer/hz/hz-2.3.1-macos.tar.gz"
  sha256 "0253a791925fef33df5b536a9c580df5882ae41ff0b9b18a03eeb2a860d4c139"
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

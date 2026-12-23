# SPDX-License-Identifier: GPL-2.0-only
# Homebrew formula for the portable hz. Install from a local clone:
#   brew install --formula packaging/hz.rb
class Hz < Formula
  desc "hyperZip (hz) - content-aware archiver, portable pure-Python edition"
  homepage "https://nattviken.com/en/projects/hz/"
  url "https://nattviken.com/filer/hz/hz-2.3.2-macos.tar.gz"
  sha256 "31a2bbe193a3fdd0c2686dac73fc3eeb5ba1e8ac6a4ba568ce752daa5427b5d5"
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

#!/usr/bin/env python3
"""tools/deko3d_shader_package.py with the zstd.exe BUILD.bat found (that tool names the build PC's).

    python tools/easy_build/package_shaders.py <zstd.exe>
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import deko3d_shader_package as package  # noqa: E402

package.ZSTD = sys.argv[1]
os.chdir(package.ROOT)
del sys.argv[1]
package.main()

"""Windows launcher console preference and real windowless process startup."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from xml.sax.saxutils import escape


ROOT = Path(__file__).resolve().parent.parent


@unittest.skipUnless(os.name == "nt", "Windows launcher")
class LauncherConsoleTests(unittest.TestCase):
    def test_preference_and_windowless_launch(self):
        dotnet = shutil.which("dotnet")
        launcher = ROOT / "launcher" / "bin" / "Release" / "net10.0-windows" / "win-x64" / "PokiNative-Launcher.dll"
        if not dotnet or not launcher.exists():
            self.skipTest("build the Windows launcher in Release and install the .NET SDK")
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            project = directory / "test.csproj"
            source = escape(str(ROOT / "tests" / "launcher_console.cs"))
            project.write_text(
                '<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup>'
                '<OutputType>Exe</OutputType><TargetFramework>net10.0-windows</TargetFramework>'
                '<UseWindowsForms>true</UseWindowsForms><ImplicitUsings>enable</ImplicitUsings>'
                '<Nullable>enable</Nullable></PropertyGroup><ItemGroup>'
                f'<Compile Include="{source}" />'
                '</ItemGroup></Project>', encoding="utf-8")
            subprocess.run([dotnet, "build", str(project), "-c", "Release", "--nologo"],
                           check=True, capture_output=True, text=True)
            executable = directory / "bin" / "Release" / "net10.0-windows" / "test.exe"
            subprocess.run([str(executable), str(launcher), str(directory)], cwd=directory,
                           check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()

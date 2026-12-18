"""Exercise the launcher's actual payload unpacker against issue #66, without game files.

Needs the .NET 10 SDK. Builds the launcher with a small synthetic embedded payload in an isolated build directory,
then calls its private unpacker through reflection. No window opens and no installed build is changed.

    .venv\\Scripts\\python tools\\check_launcher_payload.py
"""
import os
from pathlib import Path
import subprocess
import tempfile
import zipfile
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
using System.Reflection;
using System.Text;

var builder = Assembly.Load("PokiNative-Launcher").GetType("PokiNativeLauncher.Builder", throwOnError: true)!;
var unpack = builder.GetMethod("UnpackPayload", BindingFlags.NonPublic | BindingFlags.Static)!;
string root = Path.Combine(AppContext.BaseDirectory, "installed path with spaces");
Directory.CreateDirectory(Path.Combine(root, "runtime"));
Directory.CreateDirectory(Path.Combine(root, "build", "game", "obj", "runtime"));
string source = Path.Combine(root, "runtime", "resolution.c");
string obj = Path.Combine(root, "build", "game", "obj", "runtime", "resolution.o");
DateTime oldSource = new(2020, 1, 1, 0, 0, 0, DateTimeKind.Utc);
DateTime oldObject = oldSource.AddDays(1);
void Put(string path, string text, DateTime date) {
    File.WriteAllText(path, text, new UTF8Encoding(false));
    File.SetLastWriteTimeUtc(path, date);
}
void Check(bool ok, string message) {
    if (!ok) throw new Exception(message);
    Console.WriteLine("ok   " + message);
}
void Unpack(bool updated) => unpack.Invoke(null, new object[] { root, updated });

// The release carries old dates; an older build already has a newer object. Different source, same byte length.
Put(source, "old source\n", oldSource);
Put(obj, "old object\n", oldObject);
Unpack(false);
Check(File.ReadAllText(source) == "new source\n", "changed source replaced, including equal-length content");
Check(File.GetLastWriteTimeUtc(source) > File.GetLastWriteTimeUtc(obj), "changed source is newer than cached object");
Check(File.ReadAllText(obj) == "old object\n", "unpacking preserves build outputs");
Check(File.GetLastWriteTimeUtc(Path.Combine(root, "runtime", "host.h")) > oldObject, "new file receives current date");
Check(!File.Exists(Path.Combine(Directory.GetParent(root)!.FullName, "escaped.txt")), "archive traversal entry is rejected");

// Recovery from 0.3.7: the right source bytes are already installed but its object is still from the earlier release.
File.SetLastWriteTimeUtc(source, oldSource);
Unpack(true);
Check(File.GetLastWriteTimeUtc(source) > File.GetLastWriteTimeUtc(obj), "version change invalidates identical source with stale object");

// A second build on the same version must remain incremental, including after a failed build is retried.
DateTime before = File.GetLastWriteTimeUtc(source);
Unpack(false);
Check(File.GetLastWriteTimeUtc(source) == before, "same version and identical bytes preserve source date");

// Repair restores a deleted or modified source even without a version change.
File.Delete(source);
Unpack(false);
Check(File.ReadAllText(source) == "new source\n" && File.GetLastWriteTimeUtc(source) > oldObject,
      "deleted source is restored with current date");
Put(source, "bad source\n", oldSource);
Unpack(false);
Check(File.ReadAllText(source) == "new source\n" && File.GetLastWriteTimeUtc(source) > oldObject,
      "modified source is restored with current date");

// The Windows cleanup action removes only rebuild-time directories and files.
string cleanupTarget = Path.Combine(AppContext.BaseDirectory, "cleanup installation");
string cleanupRoot = Path.Combine(cleanupTarget, "PokiNative");
void CleanupPut(string relative, string text) {
    string path = Path.Combine(cleanupRoot, relative.Replace('/', Path.DirectorySeparatorChar));
    Directory.CreateDirectory(Path.GetDirectoryName(path)!);
    File.WriteAllText(path, text);
}
CleanupPut("build/game/pokinative.exe", "synthetic game");
CleanupPut("build/game/romfs-index.bin", "synthetic index");
CleanupPut("build/game/shader-prepared.bin", "synthetic shader cache");
CleanupPut("build/game/pokinative.ini", "synthetic settings");
CleanupPut("build/xlate/totk_xlate.exe", "synthetic shader translator");
CleanupPut("build/setup_state.json", "synthetic setup state");
CleanupPut("build/profile/save/user/main", "synthetic save");
CleanupPut("generated/main/main_0000.c", "synthetic generated source");
CleanupPut("build/lift/obj/main.o", "synthetic intermediate");
CleanupPut("build/game/obj/runtime.o", "synthetic intermediate");
CleanupPut("build/game/build.ninja", "synthetic build file");
CleanupPut("tools/setup_build.py", "synthetic build source");
CleanupPut("runtime/platform/windows.c", "synthetic runtime source");
CleanupPut("toolchain/msys2/bin/clang.exe", "synthetic compiler");
CleanupPut("python/python.exe", "synthetic Python");
var cleanup = builder.GetMethod("CleanupBuildFiles", BindingFlags.Public | BindingFlags.Static)!;
cleanup.Invoke(null, new object[] { cleanupTarget });
Check(!Directory.Exists(Path.Combine(cleanupRoot, "generated")) &&
      !Directory.Exists(Path.Combine(cleanupRoot, "build", "lift")) &&
      !Directory.Exists(Path.Combine(cleanupRoot, "toolchain")) &&
      !Directory.Exists(Path.Combine(cleanupRoot, "tools")) &&
      !Directory.Exists(Path.Combine(cleanupRoot, "python")),
      "Windows cleanup removes generated code, intermediates, tools and Python");
Check(File.Exists(Path.Combine(cleanupRoot, "build", "xlate", "totk_xlate.exe")),
      "Windows cleanup preserves the shader translator");
Check(File.Exists(Path.Combine(cleanupRoot, "build", "game", "pokinative.exe")) &&
      File.Exists(Path.Combine(cleanupRoot, "build", "game", "romfs-index.bin")) &&
      File.Exists(Path.Combine(cleanupRoot, "build", "game", "shader-prepared.bin")) &&
      File.Exists(Path.Combine(cleanupRoot, "build", "game", "pokinative.ini")) &&
      File.Exists(Path.Combine(cleanupRoot, "build", "setup_state.json")) &&
      File.Exists(Path.Combine(cleanupRoot, "build", "profile", "save", "user", "main")),
      "Windows cleanup preserves executable, shader cache, settings, setup state and saves");
var preparePython = builder.GetMethod("PreparePythonPayload", BindingFlags.NonPublic | BindingFlags.Static)!;
string pythonDir = Path.Combine(root, "python");
File.WriteAllText(Path.Combine(pythonDir, "pokinative-pins.txt"), "old pins");
File.WriteAllText(Path.Combine(pythonDir, "stale-package.py"), "old package");
preparePython.Invoke(null, new object[] { root, false });
Check(!Directory.Exists(pythonDir), "pin changes remove the old Python tree before bundled files are unpacked");
Unpack(false);
var builderInstance = Activator.CreateInstance(builder, nonPublic: true)!;
var setupPython = builder.GetMethod("SetupPython", BindingFlags.NonPublic | BindingFlags.Instance)!;
string python = (string)setupPython.Invoke(builderInstance, new object[] { root, (Action<string>)(_ => { }) })!;
Check(File.Exists(python) && !File.Exists(Path.Combine(pythonDir, "stale-package.py")),
      "bundled Python is restored without retaining files from older package versions");
Check(File.ReadAllText(Path.Combine(pythonDir, "python314._pth")).Contains(Path.Combine(root, "tools")) &&
      File.Exists(Path.Combine(pythonDir, "pokinative-pins.txt")),
      "bundled Python paths and pin marker are configured for the installation");
preparePython.Invoke(null, new object[] { root, true });
Check(!Directory.Exists(pythonDir), "Repair clears the managed Python tree before restoring bundled files");
Console.WriteLine("every payload check passed");
'''


def main():
    (ROOT / 'build').mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='launcher-payload-check-', dir=ROOT / 'build',
                                     ignore_cleanup_errors=True) as tmp:
        work = Path(tmp)
        payload = work / 'payload.zip'
        with zipfile.ZipFile(payload, 'w') as archive:
            for name, text in [('runtime/resolution.c', 'new source\n'), ('runtime/host.h', '// fixture\n'),
                               ('python/python.exe', 'synthetic Python\n'),
                               ('python/python314._pth', 'python314.zip\n'),
                               ('../escaped.txt', 'must not be extracted\n')]:
                entry = zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0))
                archive.writestr(entry, text)
        project = escape(str(ROOT / 'launcher' / 'PokiNativeLauncher.csproj'), {'"': '&quot;'})
        (work / 'Check.csproj').write_text(f'''<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net10.0-windows</TargetFramework>
    <UseWindowsForms>true</UseWindowsForms>
    <RuntimeIdentifier>win-x64</RuntimeIdentifier>
    <SelfContained>true</SelfContained>
    <ImplicitUsings>enable</ImplicitUsings>
  </PropertyGroup>
  <ItemGroup><ProjectReference Include="{project}" /></ItemGroup>
</Project>
''', encoding='utf-8')
        (work / 'Program.cs').write_text(HARNESS, encoding='utf-8')
        env = dict(os.environ, DOTNET_NOLOGO='1', DOTNET_CLI_TELEMETRY_OPTOUT='1')
        subprocess.run(['dotnet', 'run', '--project', str(work / 'Check.csproj'), '-c', 'Release',
                        f'-p:PayloadZip={payload}', f'-p:ArtifactsPath={work / "artifacts"}',
                        '-p:NuGetAudit=false'],
                       cwd=ROOT, env=env, check=True)


if __name__ == '__main__':
    main()

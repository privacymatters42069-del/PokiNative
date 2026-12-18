using System.Diagnostics;
using System.IO.Compression;
using System.Security.Cryptography;

namespace PokiNativeLauncher;

internal static class NvidiaRuntimeInstaller
{
    const string DlssVersion = "310.9.16";
    const string DlssUrl = "https://raw.githubusercontent.com/NVIDIA/DLSS/v310.9.16/lib/Windows_x86_64/rel/nvngx_dlss.dll";
    const long DlssSize = 58956912;
    const string DlssSha256 = "D00B5B0AB29C3CA101B70C3A5ECB3A01B7EF33766A3383A28A18623083E6123E";
    const string DlssLicenseUrl = "https://raw.githubusercontent.com/NVIDIA/DLSS/v310.9.16/LICENSE.txt";
    const long DlssLicenseSize = 26620;
    const string DlssLicenseSha256 = "D4216E39EBEF5F9B50A6712EBB37BEEB5379862A67733A9999C651F21592AAF0";

    const string StreamlineVersion = "2.14.16";
    const string StreamlineUrl = "https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip";
    const long StreamlineSize = 276016170;
    const string StreamlineSha256 = "32041E51DB0CAB709A271B72A352281B690C2ABBD669A827809401A5DD23956B";

    sealed record PinnedFile(string Name, string ArchivePath, long Size, string Sha256);
    sealed record StagedFile(string Name, string Path, long Size, string Sha256, bool ReplaceExisting = false);

    static readonly PinnedFile[] StreamlineRuntime =
    {
        new("sl.interposer.dll", "bin/x64/sl.interposer.dll", 652928, "B1D7395AEBD7B9722841D64DCF7433680020B6A8E421F851C16D5BA0C2182EDF"),
        new("sl.common.dll", "bin/x64/sl.common.dll", 843904, "38EEA3B4209AFC455636EA372B5933D65FCC13BECEC6C84D101DCFC4D8648F75"),
        new("sl.dlss_g.dll", "bin/x64/sl.dlss_g.dll", 637056, "3ED9538DF724993BEA8A050195A6A78B9C8C8A566D5B05ADE477AAB3C390E90F"),
        new("sl.reflex.dll", "bin/x64/sl.reflex.dll", 388736, "443577E869352436FF7EC8F4D9C90418D3E95368436CE219261E0F4F07A38122"),
        new("sl.pcl.dll", "bin/x64/sl.pcl.dll", 360064, "5698C38E722318681F215C9FE68E45B9BEDD51378ACC699D8EEE26E961E57770"),
        new("nvngx_dlssg.dll", "bin/x64/nvngx_dlssg.dll", 7506544, "8D59D49B36410DD6B62FEF2503A5871D347415BD85D943FA0848563A95DD50C7"),
    };

    static readonly PinnedFile[] StreamlineLicenses =
    {
        new("nvidia-streamline-license.txt", "license.txt", 1591, "7B6F23E7D6F3AD6292F9308D2B42CDC3D82AE4E9B2ABB55F230279D83BEDD43D"),
        new("nvngx_dlss.license.txt", "bin/x64/nvngx_dlss.license.txt", 26727, "3027F23CA5A46DD9CB8183FBD522983A86F64D7DAAC5982912BF9F214671F294"),
        new("reflex.license.txt", "bin/x64/reflex.license.txt", 20504, "EBF83C07FB3B2939908C3795D887AFDE3161C89A28BA391724EFC784CE1BDABE"),
    };

    static readonly PinnedFile Dlss = new("nvngx_dlss.dll", "", DlssSize, DlssSha256);
    static readonly PinnedFile DlssLicense = new(
        "nvngx_dlss.base.license.txt", "", DlssLicenseSize, DlssLicenseSha256);

    public static IReadOnlyList<string> StreamlineRuntimeNames =>
        StreamlineRuntime.Select(file => file.Name).ToArray();

    public static async Task<string> InstallDlssAsync(string directory, Action<string> progress)
    {
        string destination = Path.Combine(directory, Dlss.Name);
        if (File.Exists(destination) && HasNewerDlss(destination))
            return "A newer DLSS version is already installed. Kept that file.";
        if (Matches(Path.Combine(directory, Dlss.Name), Dlss)
            && Matches(Path.Combine(directory, DlssLicense.Name), DlssLicense))
            return $"NVIDIA DLSS {DlssVersion} and its license are already installed.";

        string workspace = CreateWorkspace();
        Exception? operationFailure = null;
        string? cleanupWarning = null;
        string result = "";
        try
        {
            EnsureNoConflict(directory, DlssLicense);
            using var http = CreateHttpClient();
            var staged = new List<StagedFile>();
            if (!Matches(destination, Dlss))
            {
                string path = Path.Combine(workspace, Dlss.Name);
                progress($"Downloading NVIDIA DLSS {DlssVersion}: 0%");
                await DownloadPinnedFileAsync(http, DlssUrl, path, Dlss.Size, Dlss.Sha256,
                    percent => progress($"Downloading NVIDIA DLSS {DlssVersion}: {percent}%"));
                staged.Add(new StagedFile(Dlss.Name, path, Dlss.Size, Dlss.Sha256, ReplaceExisting: true));
            }
            if (!Matches(Path.Combine(directory, DlssLicense.Name), DlssLicense))
            {
                string path = Path.Combine(workspace, DlssLicense.Name);
                progress("Downloading the NVIDIA DLSS license text: 0%");
                await DownloadPinnedFileAsync(http, DlssLicenseUrl, path, DlssLicense.Size, DlssLicense.Sha256,
                    percent => progress($"Downloading the NVIDIA DLSS license text: {percent}%"));
                staged.Add(new StagedFile(DlssLicense.Name, path, DlssLicense.Size, DlssLicense.Sha256));
            }
            InstallStagedFiles(directory, staged);
            result = $"NVIDIA DLSS {DlssVersion} and its license are ready.";
        }
        catch (Exception e)
        {
            operationFailure = e;
            throw;
        }
        finally
        {
            cleanupWarning = CleanupWorkspace(workspace, operationFailure);
        }
        return cleanupWarning is null ? result : result + " " + cleanupWarning;
    }

    public static async Task<string> InstallFrameGenerationAsync(string directory, Action<string> progress)
    {
        bool newerDlss = File.Exists(Path.Combine(directory, Dlss.Name))
                         && HasNewerDlss(Path.Combine(directory, Dlss.Name));
        var runtimeFiles = StreamlineRuntime.Concat(StreamlineLicenses).ToArray();
        foreach (var file in runtimeFiles) EnsureNoConflict(directory, file);
        if (!newerDlss)
        {
            EnsureNoConflict(directory, DlssLicense);
            string dlssPath = Path.Combine(directory, Dlss.Name);
            if (File.Exists(dlssPath) && !Matches(dlssPath, Dlss) && HasNewerDlss(dlssPath))
                throw new InvalidDataException("A newer NVIDIA DLSS DLL appeared during installation; no files were changed.");
        }

        string workspace = CreateWorkspace();
        Exception? operationFailure = null;
        string? cleanupWarning = null;
        string result;
        try
        {
            using var http = CreateHttpClient();
            var staged = new List<StagedFile>();
            bool needsStreamline = runtimeFiles.Any(file => !Matches(Path.Combine(directory, file.Name), file));
            if (needsStreamline)
            {
                string archivePath = Path.Combine(workspace, "streamline-sdk.zip");
                progress($"Downloading NVIDIA Streamline {StreamlineVersion}: 0%");
                await DownloadPinnedFileAsync(http, StreamlineUrl, archivePath, StreamlineSize, StreamlineSha256,
                    percent => progress($"Downloading NVIDIA Streamline {StreamlineVersion}: {percent}%"));
                using var archive = ZipFile.OpenRead(archivePath);
                foreach (var file in runtimeFiles)
                {
                    if (Matches(Path.Combine(directory, file.Name), file)) continue;
                    staged.Add(ExtractPinnedEntry(archive, file, workspace));
                }
            }

            if (!newerDlss)
            {
                string dlssPath = Path.Combine(workspace, Dlss.Name);
                if (!Matches(Path.Combine(directory, Dlss.Name), Dlss))
                {
                    progress($"Downloading NVIDIA DLSS {DlssVersion}: 0%");
                    await DownloadPinnedFileAsync(http, DlssUrl, dlssPath, Dlss.Size, Dlss.Sha256,
                        percent => progress($"Downloading NVIDIA DLSS {DlssVersion}: {percent}%"));
                    staged.Add(new StagedFile(Dlss.Name, dlssPath, Dlss.Size, Dlss.Sha256, ReplaceExisting: true));
                }
                if (!Matches(Path.Combine(directory, DlssLicense.Name), DlssLicense))
                {
                    string licensePath = Path.Combine(workspace, DlssLicense.Name);
                    progress("Downloading the NVIDIA DLSS license text: 0%");
                    await DownloadPinnedFileAsync(http, DlssLicenseUrl, licensePath, DlssLicense.Size, DlssLicense.Sha256,
                        percent => progress($"Downloading the NVIDIA DLSS license text: {percent}%"));
                    staged.Add(new StagedFile(DlssLicense.Name, licensePath, DlssLicense.Size, DlssLicense.Sha256));
                }
            }

            InstallStagedFiles(directory, staged);
            result = newerDlss
                ? $"NVIDIA Streamline {StreamlineVersion} is ready. Kept the newer DLSS DLL already installed."
                : $"NVIDIA Streamline {StreamlineVersion} and DLSS {DlssVersion} are ready.";
        }
        catch (Exception e)
        {
            operationFailure = e;
            throw;
        }
        finally
        {
            cleanupWarning = CleanupWorkspace(workspace, operationFailure);
        }
        return cleanupWarning is null ? result : result + " " + cleanupWarning;
    }

    static HttpClient CreateHttpClient()
    {
        var http = new HttpClient { Timeout = TimeSpan.FromMinutes(15) };
        http.DefaultRequestHeaders.UserAgent.ParseAdd("PokiNative-Launcher/" + Program.Version);
        return http;
    }

    static async Task DownloadPinnedFileAsync(
        HttpClient http, string url, string path, long expectedSize, string expectedHash, Action<int> progress)
    {
        using var response = await http.GetAsync(url, HttpCompletionOption.ResponseHeadersRead);
        response.EnsureSuccessStatusCode();
        if (response.Content.Headers.ContentLength is long length && length != expectedSize)
            throw new InvalidDataException($"NVIDIA's download has an unexpected size ({length} bytes; expected {expectedSize}).");

        await using var source = await response.Content.ReadAsStreamAsync();
        await using var output = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None, 1024 * 1024, true);
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        byte[] buffer = new byte[1024 * 1024];
        long received = 0;
        int shown = -5;
        int count;
        while ((count = await source.ReadAsync(buffer.AsMemory(0, buffer.Length))) != 0)
        {
            received += count;
            if (received > expectedSize) throw new InvalidDataException("NVIDIA's download is larger than expected.");
            hash.AppendData(buffer, 0, count);
            await output.WriteAsync(buffer.AsMemory(0, count));
            int percent = (int)(received * 100 / expectedSize);
            if (percent >= shown + 5) { progress(percent); shown = percent; }
        }
        await output.FlushAsync();
        if (received != expectedSize
            || !Convert.ToHexString(hash.GetHashAndReset()).Equals(expectedHash, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("NVIDIA's download did not match its pinned size and SHA-256.");
    }

    static StagedFile ExtractPinnedEntry(ZipArchive archive, PinnedFile file, string workspace)
    {
        var entry = archive.GetEntry(file.ArchivePath)
                    ?? throw new InvalidDataException($"The verified NVIDIA archive is missing {file.ArchivePath}.");
        if (entry.Length != file.Size)
            throw new InvalidDataException($"{file.ArchivePath} has an unexpected size ({entry.Length} bytes).");

        string path = Path.Combine(workspace, file.Name);
        using var source = entry.Open();
        using var output = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None);
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        byte[] buffer = new byte[64 * 1024];
        long received = 0;
        int count;
        while ((count = source.Read(buffer, 0, buffer.Length)) != 0)
        {
            received += count;
            if (received > file.Size) throw new InvalidDataException($"{file.ArchivePath} is larger than expected.");
            hash.AppendData(buffer, 0, count);
            output.Write(buffer, 0, count);
        }
        if (received != file.Size
            || !Convert.ToHexString(hash.GetHashAndReset()).Equals(file.Sha256, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException($"{file.ArchivePath} did not match its pinned size and SHA-256.");
        return new StagedFile(file.Name, path, file.Size, file.Sha256);
    }

    static void InstallStagedFiles(string directory, IReadOnlyList<StagedFile> files)
    {
        var pending = new List<(string Temporary, string Destination, bool Replace)>();
        try
        {
            foreach (var file in files)
            {
                string destination = Path.Combine(directory, file.Name);
                if (file.Name == Dlss.Name && File.Exists(destination) && HasNewerDlss(destination))
                    throw new InvalidDataException("A newer NVIDIA DLSS DLL is now installed; it was kept.");
                EnsureNoConflict(directory, new PinnedFile(file.Name, "", file.Size, file.Sha256), file.ReplaceExisting);
                if (Matches(destination, file)) continue;
                string temporary = Path.Combine(directory, "." + file.Name + "." + Guid.NewGuid().ToString("N") + ".installing");
                pending.Add((temporary, destination, file.ReplaceExisting));
                File.Copy(file.Path, temporary, false);
                if (!Matches(temporary, file))
                    throw new InvalidDataException($"The staged copy of {file.Name} failed its SHA-256 check.");
            }

            foreach (var file in pending)
                File.Move(file.Temporary, file.Destination, file.Replace);
        }
        catch (Exception installError)
        {
            var errors = new List<Exception> { installError };
            foreach (var file in pending)
            {
                if (!File.Exists(file.Temporary)) continue;
                try { File.Delete(file.Temporary); }
                catch (Exception cleanupError) { errors.Add(cleanupError); }
            }
            if (errors.Count > 1)
                throw new AggregateException("Installation failed and one or more temporary files could not be removed.", errors);
            throw;
        }
    }

    static void EnsureNoConflict(string directory, PinnedFile file, bool replaceExisting = false)
    {
        string path = Path.Combine(directory, file.Name);
        if (File.Exists(path) && !Matches(path, file) && !replaceExisting)
            throw new IOException($"{file.Name} already exists with different contents. It was kept; move or remove it before retrying.");
    }

    static bool Matches(string path, PinnedFile file) =>
        File.Exists(path) && new FileInfo(path).Length == file.Size
        && FileHash(path).Equals(file.Sha256, StringComparison.OrdinalIgnoreCase);

    static bool Matches(string path, StagedFile file) =>
        File.Exists(path) && new FileInfo(path).Length == file.Size
        && FileHash(path).Equals(file.Sha256, StringComparison.OrdinalIgnoreCase);

    static string FileHash(string path)
    {
        using var stream = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(stream));
    }

    static bool HasNewerDlss(string path)
    {
        var version = FileVersionInfo.GetVersionInfo(path);
        return new Version(version.FileMajorPart, version.FileMinorPart, version.FileBuildPart, version.FilePrivatePart)
               > new Version(310, 9, 16, 0);
    }

    static string CreateWorkspace()
    {
        string path = Path.Combine(Path.GetTempPath(), "PokiNative-NVIDIA-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(path);
        return path;
    }

    static string? CleanupWorkspace(string workspace, Exception? operationFailure)
    {
        try { Directory.Delete(workspace, true); return null; }
        catch (Exception cleanupError)
        {
            if (operationFailure != null)
                throw new AggregateException("NVIDIA runtime installation failed and temporary files could not be removed.",
                                             operationFailure, cleanupError);
            return $"Installation finished, but temporary files remain at {workspace}: {cleanupError.Message}";
        }
    }
}

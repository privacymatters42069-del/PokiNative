using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows.Forms;

static class LauncherConsoleTest
{
    [DllImport("kernel32.dll")]
    static extern IntPtr GetConsoleWindow();

    static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    [STAThread]
    static int Main(string[] args)
    {
        if (args.Length == 2 && args[0] == "--child")
        {
            File.WriteAllText(args[1], $"{GetConsoleWindow() == IntPtr.Zero}|{Environment.GetEnvironmentVariable("TOTK_HIDE_CONSOLE")}");
            return 0;
        }

        var assembly = Assembly.LoadFrom(args[0]);
        var builder = assembly.GetType("PokiNativeLauncher.Builder", true)!;
        var method = builder.GetMethod("GameStartInfo", new[] { typeof(string), typeof(bool) })!;
        ProcessStartInfo Start(bool hide) => (ProcessStartInfo)method.Invoke(null, new object[] { args[1], hide })!;
        var shown = Start(false);
        Check(!shown.CreateNoWindow && shown.Environment["TOTK_HIDE_CONSOLE"] == "0"
              && !shown.Environment.ContainsKey("POKINATIVE_WINDOWLESS"), "Visible launch settings");
        var hidden = Start(true);
        Check(hidden.CreateNoWindow && hidden.Environment["POKINATIVE_WINDOWLESS"] == "1", "Hidden launch settings");
        Directory.CreateDirectory(hidden.WorkingDirectory);
        string report = Path.Combine(args[1], "child.txt");
        hidden.FileName = Environment.ProcessPath!;
        hidden.ArgumentList.Clear();
        hidden.ArgumentList.Add("--child");
        hidden.ArgumentList.Add(report);
        using (var child = Process.Start(hidden)!)
        {
            Check(child.WaitForExit(15000), "Child timed out");
            Check(child.ExitCode == 0, "Child failed");
        }
        Check(File.ReadAllText(report) == "True|0", "Child unexpectedly has a console or wrong environment");

        var formType = assembly.GetType("PokiNativeLauncher.MainForm", true)!;
        using var form = (Form)Activator.CreateInstance(formType, new object[] { false, "Setup" })!;
        var flags = BindingFlags.Instance | BindingFlags.NonPublic;
        string settings = Path.Combine(args[1], "settings.json");
        formType.GetField("settingsFile", flags)!.SetValue(form, settings);
        var checkbox = (CheckBox)formType.GetField("hideGameConsole", flags)!.GetValue(form)!;
        checkbox.Checked = true;
        string savedJson = File.ReadAllText(settings);
        using (var saved = JsonDocument.Parse(savedJson))
            Check(saved.RootElement.GetProperty("HideGameConsole").GetBoolean(), "Preference was not saved");
        var savedType = formType.GetNestedType("Saved", BindingFlags.NonPublic)!;
        var property = savedType.GetProperty("HideGameConsole")!;
        var restored = JsonSerializer.Deserialize(savedJson, savedType)!;
        Check((bool)property.GetValue(restored)!, "Preference was not restored");
        var legacy = JsonSerializer.Deserialize(
            """{"Base":"","Update":"","Dlc":"","Keys":"","Target":"","Colour":"auto"}""", savedType)!;
        Check(!(bool)property.GetValue(legacy)!, "Old profiles must default to a visible console");
        checkbox.Checked = false;
        using (var saved = JsonDocument.Parse(File.ReadAllText(settings)))
            Check(!saved.RootElement.GetProperty("HideGameConsole").GetBoolean(), "Preference was not cleared");
        return 0;
    }
}

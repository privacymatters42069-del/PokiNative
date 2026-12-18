using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing.Drawing2D;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace PokiNativeLauncher;

/// <summary>Dialog for packing NUP files from base game, update, and optional DLC files.</summary>
class PackNupDialog : Form
{
    private static readonly Color PageColor = ColorTranslator.FromHtml("#14121F");
    private static readonly Color CardColor = ColorTranslator.FromHtml("#211E32");
    private static readonly Color ButtonColor = ColorTranslator.FromHtml("#302A46");
    private static readonly Color TextColor = ColorTranslator.FromHtml("#F0ECFF");
    private static readonly Color MutedColor = ColorTranslator.FromHtml("#C1B7D1");
    private static Color AccentColor => Theme.Current.Name == "scarlet"
        ? ColorTranslator.FromHtml("#E26077") : ColorTranslator.FromHtml("#9C75F4");
    private TableLayoutPanel layout;
    private TextBox baseBox, updateBox, dlcBox, outputBox;
    private CheckBox compressCheckBox;
    private Button browseBaseButton, browseUpdateButton, browseDlcButton, browseOutputButton;
    private Button packButton, cancelButton;
    private TextBox logBox;
    private ProgressBar progressBar;
    private Label statusLabel, elapsedLabel;
    private CancellationTokenSource? cancellationTokenSource;
    private readonly Stopwatch elapsedWatch = new();
    private readonly System.Windows.Forms.Timer elapsedTimer = new() { Interval = 1000 };

    private readonly string root;
    private readonly string keysPath;

    public PackNupDialog(string target, string keys)
    {
        root = Builder.Root(target);
        keysPath = keys.Trim();
        Text = "Pack NUP Archive";
        StartPosition = FormStartPosition.CenterParent;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        MinimizeBox = false;
        BackColor = PageColor;
        try { Icon = Icon.ExtractAssociatedIcon(Environment.ProcessPath!); } catch { }

        ClientSize = new Size(860, 800);
        var body = new Panel { Dock = DockStyle.Fill, AutoScroll = true, BackColor = PageColor, Padding = new Padding(32, 30, 32, 20) };
        var content = new TableLayoutPanel { Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1, BackColor = PageColor, Margin = Padding.Empty };
        content.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        body.Controls.Add(content);
        content.Controls.Add(NupLabel("TOOLS", 9f, ColorTranslator.FromHtml("#B49CE1"), new Padding(0, 0, 0, 12)));
        content.Controls.Add(NupLabel("Pack a standard NUP archive", 22.5f, TextColor, new Padding(0, 0, 0, 20)));

        var formCard = new NupCard { Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink };
        layout = new TableLayoutPanel { Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            ColumnCount = 1, BackColor = CardColor, Margin = Padding.Empty };
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        formCard.Controls.Add(layout);
        layout.Controls.Add(NupLabel("Pack NUP", 15f, TextColor, new Padding(0, 0, 0, 12)));
        var description = NupLabel("Uses the installation folder and prod.keys selected in Setup. Packing needs substantial free space and can take a long time.",
            10.5f, MutedColor, new Padding(0, 0, 0, 16));
        description.MaximumSize = new Size(700, 0);
        layout.Controls.Add(description);

        baseBox = NupTextBox("Base game (.xci or .nsp)");
        updateBox = NupTextBox("Update (.nsp)");
        dlcBox = NupTextBox("DLC (.nsp, optional)");
        outputBox = NupTextBox("Output NUP");

        browseBaseButton = AddRow("Base game (.xci or .nsp)", baseBox);
        browseBaseButton.Click += (_, _) => BrowseFile(baseBox, "Game files|*.xci;*.nsp");
        browseUpdateButton = AddRow("Update (.nsp)", updateBox);
        browseUpdateButton.Click += (_, _) => BrowseFile(updateBox, "NSP files|*.nsp");
        browseDlcButton = AddRow("DLC (.nsp, optional)", dlcBox);
        browseDlcButton.Click += (_, _) => BrowseFile(dlcBox, "NSP files|*.nsp");
        browseOutputButton = AddRow("Output NUP", outputBox);
        browseOutputButton.Click += (_, _) => BrowseFolder(outputBox);

        compressCheckBox = new CheckBox { Text = "Compress with zstd", AutoSize = true, ForeColor = TextColor,
            BackColor = CardColor, Font = new Font("Segoe UI", 10.5f), Margin = new Padding(0, 0, 0, 16) };
        layout.Controls.Add(compressCheckBox);
        packButton = new NupButton("Pack NUP", true) { Margin = new Padding(0) };
        packButton.Click += (_, _) => PackNup();
        layout.Controls.Add(packButton);
        formCard.Margin = new Padding(0, 0, 0, 16);
        content.Controls.Add(formCard);

        logBox = new TextBox
        {
            Dock = DockStyle.Fill, Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical, WordWrap = true,
            BackColor = PageColor, ForeColor = TextColor, BorderStyle = BorderStyle.FixedSingle, Font = new Font("Segoe UI", 10f),
        };
        var logCard = new NupCard { Dock = DockStyle.Top, Height = 240, Margin = Padding.Empty };
        logCard.Controls.Add(logBox);
        content.Controls.Add(logCard);

        statusLabel = NupLabel("Ready to pack NUP", 9.5f, MutedColor, Padding.Empty);
        statusLabel.AutoSize = false;
        statusLabel.AutoEllipsis = true;
        statusLabel.Dock = DockStyle.Fill;
        statusLabel.TextAlign = ContentAlignment.MiddleLeft;
        elapsedLabel = NupLabel("", 9.5f, MutedColor, Padding.Empty);
        elapsedLabel.AutoSize = false;
        elapsedLabel.Dock = DockStyle.Fill;
        elapsedLabel.TextAlign = ContentAlignment.MiddleRight;
        elapsedTimer.Tick += (_, _) => UpdateElapsed();
        FormClosed += (_, _) => { elapsedTimer.Stop(); elapsedTimer.Dispose(); elapsedWatch.Stop(); };
        progressBar = new ProgressBar { Style = ProgressBarStyle.Marquee, Height = 4, Dock = DockStyle.Top, Visible = false };
        cancelButton = new NupButton("Cancel");
        cancelButton.Click += (_, _) => Close();
        var buttons = new FlowLayoutPanel { Dock = DockStyle.Right, AutoSize = true, FlowDirection = FlowDirection.LeftToRight, WrapContents = false, BackColor = PageColor };
        cancelButton.Margin = new Padding(0);
        buttons.Controls.Add(cancelButton);
        var statusPanel = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, BackColor = PageColor };
        statusPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        statusPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 150));
        statusPanel.Controls.Add(statusLabel, 0, 0);
        statusPanel.Controls.Add(elapsedLabel, 1, 0);
        var bottom = new Panel { Dock = DockStyle.Bottom, Height = 76, BackColor = PageColor, Padding = new Padding(32, 8, 32, 12) };
        bottom.Controls.Add(statusPanel);
        bottom.Controls.Add(buttons);
        bottom.Controls.Add(progressBar);

        Controls.Add(body);
        Controls.Add(bottom);
        Shown += (_, _) => Theme.DarkTitleBar(this);
    }

    private static Label NupLabel(string text, float size, Color color, Padding margin) => new()
    {
        Text = text, AutoSize = true, UseMnemonic = false, ForeColor = color,
        Font = new Font("Segoe UI", size), BackColor = Color.Transparent, Margin = margin,
    };

    private static TextBox NupTextBox(string placeholder) => new()
    {
        BackColor = PageColor, ForeColor = TextColor, BorderStyle = BorderStyle.None,
        Font = new Font("Segoe UI", 10f), Dock = DockStyle.Fill, PlaceholderText = placeholder,
    };

    private Button AddRow(string label, TextBox box)
    {
        layout.Controls.Add(NupLabel(label, 9.75f, MutedColor, new Padding(0, 0, 0, 8)));
        var row = new TableLayoutPanel { Dock = DockStyle.Top, AutoSize = true, ColumnCount = 2,
            BackColor = CardColor, Margin = new Padding(0, 0, 0, 16) };
        row.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        row.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        row.Controls.Add(new NupField(box), 0, 0);
        var browse = new NupButton("Browse ...") { Margin = Padding.Empty };
        row.Controls.Add(browse, 1, 0);
        layout.Controls.Add(row);
        return browse;
    }

    private sealed class NupCard : Panel
    {
        public NupCard()
        {
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            BackColor = CardColor;
            Padding = new Padding(24);
        }
        protected override void OnPaintBackground(PaintEventArgs e)
        {
            e.Graphics.Clear(Parent?.BackColor ?? PageColor);
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            using var path = Theme.Rounded(new RectangleF(0, 0, Width - 1, Height - 1), 16);
            using var brush = new SolidBrush(CardColor);
            e.Graphics.FillPath(brush, path);
        }
    }

    private sealed class NupField : Panel
    {
        private readonly TextBox box;
        public NupField(TextBox input)
        {
            SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            box = input;
            BackColor = PageColor;
            Height = 44;
            Dock = DockStyle.Fill;
            Padding = new Padding(12, 12, 12, 8);
            Margin = new Padding(0, 0, 10, 0);
            Controls.Add(box);
            box.GotFocus += (_, _) => Invalidate();
            box.LostFocus += (_, _) => Invalidate();
        }
        protected override void OnPaintBackground(PaintEventArgs e)
        {
            e.Graphics.Clear(CardColor);
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            using var path = Theme.Rounded(new RectangleF(0, 0, Width - 1, Height - 1), 4);
            using var brush = new SolidBrush(PageColor);
            using var border = new Pen(box.Focused ? AccentColor : ColorTranslator.FromHtml("#595263"));
            e.Graphics.FillPath(brush, path);
            e.Graphics.DrawPath(border, path);
        }
    }

    private sealed class NupButton : Button
    {
        private readonly bool primary;
        private bool hover;
        public NupButton(string text, bool primary = false)
        {
            this.primary = primary;
            SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
            Text = text;
            Font = new Font("Segoe UI", 10f);
            Height = 44;
            Width = Math.Max(108, TextRenderer.MeasureText(text, Font).Width + 40);
            FlatStyle = FlatStyle.Flat;
            FlatAppearance.BorderSize = 0;
            Cursor = Cursors.Hand;
        }
        protected override void OnMouseEnter(EventArgs e) { hover = true; Invalidate(); base.OnMouseEnter(e); }
        protected override void OnMouseLeave(EventArgs e) { hover = false; Invalidate(); base.OnMouseLeave(e); }
        protected override void OnEnabledChanged(EventArgs e) { Invalidate(); base.OnEnabledChanged(e); }
        protected override void OnPaint(PaintEventArgs e)
        {
            e.Graphics.Clear(Parent?.BackColor ?? CardColor);
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            Color color = primary ? AccentColor : ButtonColor;
            if (hover && Enabled) color = Theme.Mix(color, Color.White, 0.12f);
            if (!Enabled) color = Theme.Mix(color, PageColor, 0.5f);
            using var path = Theme.Rounded(new RectangleF(0, 0, Width - 1, Height - 1), 9);
            using var brush = new SolidBrush(color);
            e.Graphics.FillPath(brush, path);
            TextRenderer.DrawText(e.Graphics, Text, Font, ClientRectangle, Enabled ? TextColor : MutedColor,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
            if (Focused) ControlPaint.DrawFocusRectangle(e.Graphics, Rectangle.Inflate(ClientRectangle, -5, -5), TextColor, color);
        }
    }

    private void BrowseFile(TextBox textBox, string filter)
    {
        using var dialog = new OpenFileDialog { Filter = filter };
        if (dialog.ShowDialog(this) == DialogResult.OK)
            textBox.Text = dialog.FileName;
    }

    private void BrowseFolder(TextBox textBox)
    {
        using var dialog = new SaveFileDialog { Filter = "NUP files|*.nup", DefaultExt = "nup" };
        if (dialog.ShowDialog(this) == DialogResult.OK)
            textBox.Text = dialog.FileName;
    }

    private void PackNup()
    {
        string basePath = baseBox.Text.Trim();
        string updatePath = updateBox.Text.Trim();
        string outputPath = outputBox.Text.Trim();

        if (string.IsNullOrEmpty(basePath) || !File.Exists(basePath))
        {
            MessageBox.Show(this, "Please select a valid base game file", "Invalid Base Game", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }

        if (string.IsNullOrEmpty(updatePath) || !File.Exists(updatePath))
        {
            MessageBox.Show(this, "Please select a valid update file", "Invalid Update", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }

        if (string.IsNullOrEmpty(outputPath))
        {
            MessageBox.Show(this, "Please specify an output file path", "Invalid Output", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }

        string dlcPath = dlcBox.Text.Trim();
        if (dlcPath.Length > 0 && !File.Exists(dlcPath))
        {
            MessageBox.Show(this, "The DLC file was not found; clear the field or pick a valid NSP", "Invalid DLC", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }

        if (!File.Exists(keysPath))
        {
            MessageBox.Show(this, "Choose your prod.keys on the Setup page before packing.", "Missing prod.keys",
                            MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }

        // Disable controls
        packButton.Enabled = false;
        cancelButton.Enabled = false;
        statusLabel.Text = "Starting NUP packing...";
        statusLabel.ForeColor = Theme.Muted;
        progressBar.Style = ProgressBarStyle.Marquee;
        progressBar.Visible = true;
        logBox.Clear();
        elapsedWatch.Restart();
        UpdateElapsed();
        elapsedTimer.Start();

        // Start packing in background
        cancellationTokenSource = new CancellationTokenSource();
        bool compress = compressCheckBox.Checked;
        _ = Task.Run(() => RunPacking(basePath, updatePath, dlcPath, outputPath, compress, cancellationTokenSource.Token));
    }

    private async Task RunPacking(string basePath, string updatePath, string dlcPath, string outputPath, bool compress, CancellationToken cancellation)
    {
        try
        {
            Log("Starting NUP packing...");
            
            // Build command line
            var args = new StringBuilder();
            args.Append($"\"{outputPath}\" ");
            args.Append($"--base \"{basePath}\" ");
            args.Append($"--update \"{updatePath}\" ");
            args.Append($"--keys \"{keysPath}\" ");
            
            if (dlcPath.Length > 0)
                args.Append($"--dlc \"{dlcPath}\" ");
            
            if (compress)
                args.Append("--compress ");
            
            // Same Python and tools folder the Mods page uses
            string pythonPath = Builder.IsSourceRoot(root)
                ? Path.Combine(root, ".venv", "Scripts", "python.exe")
                : Path.Combine(root, "python", "python.exe");
            if (!File.Exists(pythonPath))
                throw new Exception("Python is missing in the game folder: press Repair in Setup.");
            
            string toolPath = Path.Combine(root, "tools", "pack_nup.py");
            if (!File.Exists(toolPath))
                throw new Exception($"tools\\pack_nup.py not found in {root}: press Update or Repair in Setup.");
            
            Log($"Python: {pythonPath}");
            Log($"Tool: {toolPath}");
            Log($"Command: {args}");
            Log("");
            
            // Run Python tool
            var psi = new ProcessStartInfo(pythonPath, $"\"{toolPath}\" {args}")
            {
                WorkingDirectory = root,
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true,
            };
            
            using var process = Process.Start(psi);
            if (process == null)
                throw new Exception("Failed to start Python process");
            
            using var cancellationRegistration = cancellation.Register(() =>
            {
                try { process.Kill(entireProcessTree: true); }
                catch { }
            });
            
            Task<string> stderr = process.StandardError.ReadToEndAsync();
            string? line;
            while ((line = await process.StandardOutput.ReadLineAsync()) != null)
            {
                string outputLine = line;
                BeginInvoke(() => ShowOutput(outputLine));
            }
            
            string errors = await stderr;
            if (!string.IsNullOrEmpty(errors))
                BeginInvoke(() => logBox.AppendText(errors + Environment.NewLine));
            
            await process.WaitForExitAsync();
            int exitCode = process.ExitCode;
            
            BeginInvoke(() =>
            {
                StopElapsed();
                if (exitCode == 0)
                {
                    Log("");
                    Log("NUP packing completed successfully!");
                    statusLabel.Text = "NUP packed successfully";
                    statusLabel.ForeColor = System.Drawing.Color.LimeGreen;
                    
                    // Save log to file
                    string logPath = Path.ChangeExtension(outputPath, ".log");
                    try
                    {
                        File.WriteAllText(logPath, logBox.Text);
                        Log($"Log saved to: {logPath}");
                    }
                    catch (IOException e) { Log($"NUP created, but the log could not be saved: {e.Message}"); }
                    catch (UnauthorizedAccessException e) { Log($"NUP created, but the log could not be saved: {e.Message}"); }
                }
                else
                {
                    Log("");
                    Log($"Packing failed with exit code {exitCode}");
                    statusLabel.Text = "Packing failed";
                    statusLabel.ForeColor = System.Drawing.Color.Red;
                }
                
                progressBar.Visible = false;
                packButton.Enabled = true;
                cancelButton.Text = "Close";
                cancelButton.Enabled = true;
            });
        }
        catch (OperationCanceledException)
        {
            BeginInvoke(() =>
            {
                StopElapsed();
                Log("Packing cancelled by user");
                statusLabel.Text = "Cancelled";
                progressBar.Visible = false;
                packButton.Enabled = true;
                cancelButton.Enabled = true;
            });
        }
        catch (Exception e)
        {
            BeginInvoke(() =>
            {
                StopElapsed();
                Log($"Error: {e.Message}");
                statusLabel.Text = "Error occurred";
                statusLabel.ForeColor = System.Drawing.Color.Red;
                progressBar.Visible = false;
                packButton.Enabled = true;
                cancelButton.Enabled = true;
            });
        }
    }

    private void ShowOutput(string line)
    {
        logBox.AppendText(line + Environment.NewLine);
        string message = line.Length > 11 && line[0] == '[' && line[9] == ']' && line[10] == ' '
            ? line.Substring(11) : line;
        if (message == "Reading base game and update..."
            || message == "Extracting the base RomFS..."
            || message == "Merging the update RomFS..."
            || message == "Extracting the merged update RomFS..."
            || message == "Cleaning up temporary files..."
            || (message.StartsWith("Reading DLC ", StringComparison.Ordinal) && message.EndsWith("...", StringComparison.Ordinal))
            || (message.StartsWith("Writing ", StringComparison.Ordinal) && message.EndsWith(" NUP titles...", StringComparison.Ordinal)))
            statusLabel.Text = message;
    }

    private void UpdateElapsed() => elapsedLabel.Text = $"Elapsed: {MainForm.FormatElapsed(elapsedWatch.Elapsed)}";

    private void StopElapsed()
    {
        elapsedTimer.Stop();
        elapsedWatch.Stop();
        UpdateElapsed();
    }

    private void Log(string message)
    {
        if (InvokeRequired)
        {
            BeginInvoke(() => Log(message));
            return;
        }
        logBox.AppendText($"[{DateTime.Now:HH:mm:ss}] {message}{Environment.NewLine}");
    }
}

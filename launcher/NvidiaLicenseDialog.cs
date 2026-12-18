using System.Diagnostics;

namespace PokiNativeLauncher;

internal sealed class NvidiaLicenseDialog : Form
{
    readonly CheckBox accept = new()
    {
        AutoSize = true,
        Text = "I am of legal age (or have guardian consent) and accept these NVIDIA terms.",
    };
    readonly Button continueButton = Theme.Button("Accept and continue", true);

    NvidiaLicenseDialog(string product, IReadOnlyList<(string Name, string Url)> licenses)
    {
        Text = "NVIDIA software license terms";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        StartPosition = FormStartPosition.CenterParent;
        MinimizeBox = false;
        MaximizeBox = false;
        ShowInTaskbar = false;
        ClientSize = new Size(590, 110 + licenses.Count * 32 + 100);
        BackColor = Theme.Back;

        var intro = Theme.Label(
            $"Before installing {product}, review the applicable NVIDIA licenses. The files are downloaded directly from NVIDIA and are not included with PokiNative.",
            9.5f);
        intro.Location = new Point(20, 18);
        intro.MaximumSize = new Size(550, 0);
        Controls.Add(intro);

        var linkTop = intro.Bottom + 8;
        for (int i = 0; i < licenses.Count; i++)
        {
            var (name, url) = licenses[i];
            var link = new LinkLabel
            {
                AutoSize = true,
                Location = new Point(20, linkTop + i * 32),
                Text = name,
                LinkColor = Theme.Accent,
                ActiveLinkColor = Theme.Accent,
                VisitedLinkColor = Theme.Accent,
                BackColor = Theme.Back,
                Tag = url,
            };
            link.LinkClicked += (_, _) =>
            {
                try { Process.Start(new ProcessStartInfo((string)link.Tag!) { UseShellExecute = true }); }
                catch (Exception e)
                {
                    MessageBox.Show(this, "Could not open the license page: " + e.Message,
                                    "NVIDIA license", MessageBoxButtons.OK, MessageBoxIcon.Error);
                }
            };
            Controls.Add(link);
        }

        accept.Location = new Point(20, linkTop + licenses.Count * 32 + 12);
        accept.ForeColor = Theme.Text;
        accept.BackColor = Theme.Back;
        accept.CheckedChanged += (_, _) => continueButton.Enabled = accept.Checked;
        Controls.Add(accept);

        continueButton.Enabled = false;
        continueButton.Location = new Point(ClientSize.Width - 190, ClientSize.Height - 54);
        continueButton.Click += (_, _) => DialogResult = DialogResult.OK;
        Controls.Add(continueButton);

        var cancel = Theme.Button("Cancel");
        cancel.Location = new Point(ClientSize.Width - 290, ClientSize.Height - 54);
        cancel.Click += (_, _) => DialogResult = DialogResult.Cancel;
        Controls.Add(cancel);

        AcceptButton = continueButton;
        CancelButton = cancel;
    }

    public static bool ShowFor(IWin32Window owner, string product, IReadOnlyList<(string Name, string Url)> licenses)
    {
        using var dialog = new NvidiaLicenseDialog(product, licenses);
        return dialog.ShowDialog(owner) == DialogResult.OK;
    }
}

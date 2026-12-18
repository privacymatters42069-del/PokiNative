using System.ComponentModel;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;

namespace PokiNativeLauncher;

// The launcher's dark look: rounded buttons, fields and cards, glyph icons from the Windows icon font. The accent follows
// the game: violet for Violet, red for Scarlet (build/setup_info.json after a build, or the player's choice).
static class Theme
{
    // An edition's palette: page, sidebar, card, field and border colours, text, and two accents (the second for
    // gradients and highlights). Violet: night indigo with violet and a neon cyan (the future); Scarlet: warm wine with
    // scarlet and amber (the past); neutral before a build.
    public record Palette(string Name, Color Back, Color Panel, Color Card, Field_ Fields, Color Text, Color Muted,
                          Color Accent, Color Accent2, Color Sky1, Color Sky2, Color Glow);
    public record Field_(Color Field, Color Border);

    public static readonly Palette VioletPalette = new("violet",
        Color.FromArgb(16, 14, 25), Color.FromArgb(21, 18, 31), Color.FromArgb(33, 27, 48),
        new(Color.FromArgb(26, 23, 38), Color.FromArgb(50, 48, 64)), Color.FromArgb(245, 242, 255), Color.FromArgb(167, 160, 183),
        Color.FromArgb(180, 154, 255), Color.FromArgb(136, 112, 202), Color.FromArgb(16, 14, 25), Color.FromArgb(60, 37, 98),
        Color.FromArgb(180, 154, 255));
    public static readonly Palette ScarletPalette = new("scarlet",
        Color.FromArgb(23, 9, 12), Color.FromArgb(29, 11, 16), Color.FromArgb(40, 17, 22),
        new(Color.FromArgb(33, 15, 19), Color.FromArgb(74, 52, 56)), Color.FromArgb(255, 242, 239), Color.FromArgb(180, 161, 161),
        Color.FromArgb(255, 128, 111), Color.FromArgb(244, 166, 133), Color.FromArgb(28, 9, 13), Color.FromArgb(105, 30, 38),
        Color.FromArgb(255, 128, 111));
    public static readonly Palette NeutralPalette = new("neutral",
        Color.FromArgb(19, 19, 25), Color.FromArgb(28, 28, 36), Color.FromArgb(33, 33, 43),
        new(Color.FromArgb(44, 44, 56), Color.FromArgb(62, 62, 78)), Color.FromArgb(236, 236, 244), Color.FromArgb(150, 150, 168),
        Color.FromArgb(139, 92, 246), Color.FromArgb(229, 72, 77), Color.FromArgb(18, 18, 30), Color.FromArgb(48, 36, 70),
        Color.FromArgb(139, 92, 246));

    public static Palette Current = NeutralPalette;
    public static Color Back = NeutralPalette.Back, Panel = NeutralPalette.Panel, Card = NeutralPalette.Card,
                        Field = NeutralPalette.Fields.Field, Border = NeutralPalette.Fields.Border, Text = NeutralPalette.Text,
                        Muted = NeutralPalette.Muted, Accent = NeutralPalette.Accent, Accent2 = NeutralPalette.Accent2,
                        Glow = NeutralPalette.Glow;
    public static readonly Color Error = Color.FromArgb(255, 120, 120);
    public static readonly Color Good = Color.FromArgb(74, 222, 128);
    public static readonly Color Violet = VioletPalette.Accent;
    public static readonly Color Scarlet = ScarletPalette.Accent;

    public static Palette PaletteFor(string game) => game == "scarlet" ? ScarletPalette : game == "violet" ? VioletPalette : NeutralPalette;
    public static Color AccentFor(string game) => PaletteFor(game).Accent;
    public static Color Mix(Color a, Color b, float t) =>
        Color.FromArgb((int)(a.R + (b.R - a.R) * t), (int)(a.G + (b.G - a.G) * t), (int)(a.B + (b.B - a.B) * t));
    public static Color Alpha(Color c, int a) => Color.FromArgb(Math.Clamp(a, 0, 255), c);

    // Switches the palette: every control whose back or fore colour is one of the old palette's takes the new one
    // (controls are built with Theme.Card and friends), custom-painted ones read the statics when they paint.
    public static void SetPalette(Palette p, Control root)
    {
        if (p == Current) { root.Invalidate(true); return; }
        var map = new Dictionary<int, Color>
        {
            [Back.ToArgb()] = p.Back, [Panel.ToArgb()] = p.Panel, [Card.ToArgb()] = p.Card, [Field.ToArgb()] = p.Fields.Field,
            [Border.ToArgb()] = p.Fields.Border, [Text.ToArgb()] = p.Text, [Muted.ToArgb()] = p.Muted,
        };
        void Walk(Control c)
        {
            if (map.TryGetValue(c.BackColor.ToArgb(), out var nb) && c.BackColor.A == 255) c.BackColor = nb;
            if (map.TryGetValue(c.ForeColor.ToArgb(), out var nf)) c.ForeColor = nf;
            if (c is LinkLabel link && link.LinkColor.ToArgb() == Accent2.ToArgb()) link.LinkColor = p.Accent2;
            foreach (Control k in c.Controls) Walk(k);
        }
        Walk(root);
        Current = p;
        (Back, Panel, Card, Field, Border, Text, Muted, Accent, Accent2, Glow) =
            (p.Back, p.Panel, p.Card, p.Fields.Field, p.Fields.Border, p.Text, p.Muted, p.Accent, p.Accent2, p.Glow);
        root.Invalidate(true);
    }

    // Segoe Fluent Icons (Windows 11), else Segoe MDL2 Assets (Windows 10): the same code points for these glyphs.
    public static readonly string IconFont = FontFamily.Families.Any(f => f.Name == "Segoe Fluent Icons")
        ? "Segoe Fluent Icons" : "Segoe MDL2 Assets";
    public const string GlyphSetup = "", GlyphSettings = "", GlyphUpdate = "", GlyphPlay = "",
                        GlyphFolder = "", GlyphRepair = "", GlyphBuild = "", GlyphStop = "",
                        GlyphHome = "", GlyphSave = "", GlyphGame = "", GlyphShaders = "",
                        GlyphCheck = "", GlyphFeedback = "", GlyphExport = "", GlyphImport = "",
                        GlyphHistory = "";

    [DllImport("dwmapi.dll")]
    static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

    // A dark title bar (Windows 10 2004 and later) and rounded window corners (Windows 11); older systems keep theirs.
    public static void DarkTitleBar(Form f)
    {
        int on = 1;
        if (DwmSetWindowAttribute(f.Handle, 20, ref on, sizeof(int)) != 0) DwmSetWindowAttribute(f.Handle, 19, ref on, sizeof(int));
        int round = 2;
        DwmSetWindowAttribute(f.Handle, 33, ref round, sizeof(int));
    }

    public static GraphicsPath Rounded(RectangleF r, float radius)
    {
        var p = new GraphicsPath();
        float d = Math.Min(radius * 2, Math.Min(r.Width, r.Height));
        if (d <= 1 || r.Width <= 1 || r.Height <= 1)
        {
            // no room for arcs (a control of no size while the window is minimised): GDI+ throws on an arc of size 0
            p.AddRectangle(new RectangleF(r.X, r.Y, Math.Max(r.Width, 1), Math.Max(r.Height, 1)));
            return p;
        }
        p.AddArc(r.X, r.Y, d, d, 180, 90);
        p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
        p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
        p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
        p.CloseFigure();
        return p;
    }

    public static Button Button(string text, bool primary = false, string glyph = "") =>
        new RoundButton { Text = text, Primary = primary, Glyph = glyph };


    public static TextBox TextBox() => new()
    {
        BackColor = Field, ForeColor = Text, BorderStyle = BorderStyle.None, Dock = DockStyle.Fill, Font = new Font("Segoe UI", 8.5f),
    };

    public static Label Label(string text, float size = 10f, bool muted = false, FontStyle style = FontStyle.Regular) => new()
    {
        Text = text, AutoSize = true, UseMnemonic = false, ForeColor = muted ? Muted : Text,
        Font = new Font("Segoe UI", size <= 12f ? size * 0.85f : size, style),
        BackColor = Color.Transparent,
    };
}

// A rounded, flat button: the accent when primary, else a field colour; lighter under the mouse, dim when disabled.
class RoundButton : Button
{
    bool hover;
    public bool Primary { get; set; }
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Glyph { get; set; } = "";
    public int Radius { get; set; } = 8;

    public RoundButton()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.SupportsTransparentBackColor, true);
        FlatStyle = FlatStyle.Flat;
        FlatAppearance.BorderSize = 0;
        Cursor = Cursors.Hand;
        Font = new Font("Segoe UI Semibold", 9f);
        Height = 36;
        Margin = new Padding(0, 0, 10, 0);
        AutoSize = false;
    }

    protected override void OnTextChanged(EventArgs e) { base.OnTextChanged(e); FitWidth(); }
    protected override void OnFontChanged(EventArgs e) { base.OnFontChanged(e); FitWidth(); }
    void FitWidth()
    {
        if (Dock != DockStyle.None || Anchor.HasFlag(AnchorStyles.Right) && Anchor.HasFlag(AnchorStyles.Left)) return;
        int glyph = Glyph != "" ? 26 : 0;
        Width = Math.Max(96, TextRenderer.MeasureText(Text, Font).Width + 36 + glyph);
    }
    protected override void OnMouseEnter(EventArgs e) { hover = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { hover = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnEnabledChanged(EventArgs e) { Invalidate(); base.OnEnabledChanged(e); }
    protected override void OnGotFocus(EventArgs e) { Invalidate(); base.OnGotFocus(e); }
    protected override void OnLostFocus(EventArgs e) { Invalidate(); base.OnLostFocus(e); }
    protected override void OnPaintBackground(PaintEventArgs e) { if (BackColor.A == 255 || FindHero() == null) base.OnPaintBackground(e); }
    Hero? FindHero() { for (var p = Parent; p != null; p = p.Parent) if (p is Hero h) return h; return null; }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        if (BackColor.A == 255) g.Clear(Parent?.BackColor ?? Theme.Back);
        else if (FindHero() is Hero hero) hero.PaintBehind(g, this);   // on the hero: its scene behind the rounded corners
        Color fill = !Enabled ? Theme.Mix(Theme.Field, Theme.Back, 0.4f)
            : Primary ? Theme.Mix(Theme.Accent, Color.White, hover ? 0.68f : 0.56f)
            : hover ? Theme.Mix(Theme.Field, Theme.Accent, 0.14f) : Theme.Mix(Theme.Panel, Theme.Accent, 0.08f);
        using (var path = Theme.Rounded(new RectangleF(0, 0, Width - 1, Height - 1), Radius))
        {
            using var b = new SolidBrush(fill);
            g.FillPath(b, path);
            using var edge = new Pen(Primary ? Theme.Alpha(Theme.Accent, 70) : Theme.Alpha(Theme.Border, 90));
            g.DrawPath(edge, path);
        }
        if (Focused && Pad.Active)
        {
            using var ring = Theme.Rounded(new RectangleF(1, 1, Width - 3, Height - 3), Radius);
            using var pen = new Pen(Theme.Accent2, 2f);
            g.DrawPath(pen, ring);
        }
        Color fore = !Enabled ? Theme.Muted : Primary
            ? Theme.Current.Name == "scarlet" ? Color.FromArgb(59, 26, 24) : Color.FromArgb(37, 26, 57)
            : Theme.Text;
        int glyphW = Glyph != "" ? (int)(Font.Size * 2.2f) : 0;
        var textSize = TextRenderer.MeasureText(Text, Font);
        int x = (Width - textSize.Width - glyphW) / 2;
        if (Glyph != "")
        {
            using var gf = new Font(Theme.IconFont, Font.Size * 0.95f);
            TextRenderer.DrawText(g, Glyph, gf, new Rectangle(x, 0, glyphW, Height), fore,
                                  TextFormatFlags.VerticalCenter | TextFormatFlags.Left | TextFormatFlags.NoPadding);
        }
        TextRenderer.DrawText(g, Text, Font, new Rectangle(x + glyphW, 0, textSize.Width + 2, Height), fore,
                              TextFormatFlags.VerticalCenter | TextFormatFlags.Left);
    }
}

// User-supplied edition artwork, shared for the lifetime of the application.
static class Artwork
{
    static readonly Dictionary<string, Image?> images = new();
    public static Image? Get(string name)
    {
        if (images.TryGetValue(name, out var image)) return image;
        using var stream = typeof(Artwork).Assembly.GetManifestResourceStream(name);
        return images[name] = stream != null ? new Bitmap(stream) : null;
    }
    public static void Badge(Graphics g, string text, Rectangle box, Color color)
    {
        var state = g.Save();
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var face = new RectangleF(box.X + 0.5f, box.Y + 0.5f, box.Width - 1, box.Height - 3);
        using (var shadow = new SolidBrush(Color.FromArgb(115, Color.Black)))
            g.FillEllipse(shadow, box.X, box.Y + 3, box.Width, box.Height - 2);
        using (var fill = new LinearGradientBrush(face, Theme.Mix(color, Color.White, 0.35f), Theme.Mix(color, Color.Black, 0.3f), 90f))
            g.FillEllipse(fill, face);
        using (var edge = new Pen(Theme.Mix(color, Color.Black, 0.5f))) g.DrawEllipse(edge, face);
        var inner = RectangleF.Inflate(face, -1, -1);
        using (var shine = new Pen(Color.FromArgb(165, Color.White))) g.DrawArc(shine, inner, 195, 150);
        using var glyph = new GraphicsPath();
        using var family = new FontFamily("Segoe UI");
        glyph.AddString(text, family, (int)FontStyle.Bold, box.Height * 0.61f, PointF.Empty, StringFormat.GenericTypographic);
        // Centre the visible ink, rather than the font's asymmetric line box (especially noticeable on B).
        var ink = glyph.GetBounds();
        using var move = new Matrix();
        move.Translate(face.X + (face.Width - ink.Width) / 2 - ink.X, face.Y + (face.Height - ink.Height) / 2 - ink.Y);
        glyph.Transform(move);
        using var white = new SolidBrush(Color.White);
        g.FillPath(white, glyph);
        g.Restore(state);
    }
}

class LogoMark : Control
{
    public string Edition = "neutral";
    public LogoMark() => SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent?.BackColor ?? Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        using var path = Theme.Rounded(new RectangleF(0, 0, Width, Height), 9);
        g.SetClip(path);
        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
        if (Artwork.Get($"icon-{Edition}.png") is Image image) g.DrawImage(image, ClientRectangle);
    }
}

class BackHint : Control
{
    public BackHint() => SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
    protected override void OnPaint(PaintEventArgs e)
    {
        e.Graphics.Clear(Parent?.BackColor ?? Theme.Panel);
        e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
        int y = (Height - 24) / 2;
        Artwork.Badge(e.Graphics, "B", new Rectangle(0, y, 24, 24), Color.FromArgb(190, 57, 52));
        TextRenderer.DrawText(e.Graphics, "Back", Font, new Rectangle(29, 0, Width - 29, Height - 2), Theme.Text,
                              TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding);
    }
}

// A sidebar entry: glyph and name, a rounded highlight and an accent pill when selected.
class NavButton : Control
{
    bool hover;
    public string Glyph = "";
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Selected { get => selected; set { selected = value; Invalidate(); } }
    bool selected;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool PadCursor { get => padCursor; set { padCursor = value; Invalidate(); } }   // the controller's cursor (PadNav.cs)
    bool padCursor;

    public NavButton()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
        Cursor = Cursors.Hand;
        Height = 48;
        Font = new Font("Segoe UI", 10.5f);
    }
    protected override void OnMouseEnter(EventArgs e) { hover = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { hover = false; Invalidate(); base.OnMouseLeave(e); }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.Clear(Theme.Panel);
        if (selected || hover)
        {
            var bounds = new RectangleF(10, 3, Width - 21, Height - 7);
            using var path = Theme.Rounded(bounds, 8);
            using var b = new LinearGradientBrush(ClientRectangle,
                selected ? Theme.Mix(Theme.Panel, Theme.Accent, 0.18f) : Theme.Field,
                selected ? Theme.Mix(Theme.Panel, Theme.Accent, 0.08f) : Theme.Panel, 0f);
            g.FillPath(b, path);
            if (selected)
            {
                using var edge = new Pen(Theme.Alpha(Theme.Accent, 38));
                g.DrawPath(edge, path);
            }
        }
        if (padCursor)
        {
            using var ring = Theme.Rounded(new RectangleF(10, 3, Width - 21, Height - 7), 8);
            using var pen = new Pen(Theme.Accent2, 2f);
            g.DrawPath(pen, ring);
        }
        if (selected)
        {
            using var pill = Theme.Rounded(new RectangleF(10, 13, 4, Height - 26), 2);
            using var b = new SolidBrush(Theme.Accent);
            g.FillPath(b, pill);
        }
        Color fore = selected ? Theme.Mix(Theme.Accent, Color.White, 0.28f) : Theme.Muted;
        using var gf = new Font(Theme.IconFont, 12f);
        TextRenderer.DrawText(g, Glyph, gf, new Rectangle(26, 0, 28, Height), selected ? Theme.Accent : fore,
                              TextFormatFlags.VerticalCenter | TextFormatFlags.Left | TextFormatFlags.NoPadding);
        TextRenderer.DrawText(g, Text, Font, new Rectangle(58, 0, Width - 100, Height), fore,
                              TextFormatFlags.VerticalCenter | TextFormatFlags.Left);
        if (padCursor) Artwork.Badge(g, "A", new Rectangle(Width - 48, (Height - 24) / 2, 24, 24), Color.FromArgb(68, 137, 58));
    }
}


// A rounded card in a slightly lighter colour than the page; its children sit inside the padding.
class Card : Panel
{
    public Card()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Card;
        Padding = new Padding(18, 16, 18, 16);
        Margin = new Padding(0, 0, 0, 14);
    }
    protected override void OnPaintBackground(PaintEventArgs e)
    {
        e.Graphics.Clear(Parent?.BackColor ?? Theme.Back);
        if (Width < 2 || Height < 2) return;
        e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
        using var path = Theme.Rounded(new RectangleF(0, 0, Width - 1, Height - 1), 15);
        Color top = Theme.Current.Name == "scarlet" ? Color.FromArgb(51, 22, 29)
            : Theme.Current.Name == "violet" ? Color.FromArgb(34, 29, 48)
            : Color.FromArgb(38, 38, 48);
        Color bottom = Theme.Current.Name == "scarlet" ? Color.FromArgb(31, 13, 17)
            : Theme.Current.Name == "violet" ? Color.FromArgb(24, 21, 34)
            : Color.FromArgb(28, 28, 38);
        using var b = new LinearGradientBrush(ClientRectangle,
            Theme.Mix(Theme.Card, top, 0.55f),
            Theme.Mix(Theme.Card, bottom, 0.55f), 145f);
        e.Graphics.FillPath(b, path);
        using var edge = new Pen(Theme.Mix(Theme.Card, Theme.Border, 0.42f));
        e.Graphics.DrawPath(edge, path);
    }
}

// A text box inside a rounded field that shows the accent while it has the focus.
class Field : Panel
{
    public readonly TextBox Box;
    public Field(TextBox box)
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        Box = box;
        BackColor = Theme.Field;
        Height = 44;
        Padding = new Padding(12, 12, 12, 8);
        Dock = DockStyle.Fill;
        Margin = new Padding(0, 4, 10, 4);
        box.Dock = DockStyle.Fill;
        Controls.Add(box);
        box.GotFocus += (_, _) => Invalidate();
        box.LostFocus += (_, _) => Invalidate();
    }
    protected override void OnPaintBackground(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent?.BackColor ?? Theme.Card);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        using var path = Theme.Rounded(new RectangleF(0, 0, Width - 1, Height - 1), 9);
        using var b = new SolidBrush(Theme.Field);
        g.FillPath(b, path);
        using var pen = new Pen(Box.Focused && Pad.Active ? Theme.Accent2 : Box.Focused ? Theme.Accent : Theme.Border,
                                Box.Focused && Pad.Active ? 2 : 1);
        g.DrawPath(pen, path);
    }
}

// Buffered containers keep a page's paint and layout changes in one surface during scrolling and navigation.
class Surface : Panel
{
    public bool Glow { get; set; }

    public Surface()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer |
                 ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Back;
    }

    protected override void OnPaintBackground(PaintEventArgs e)
    {
        e.Graphics.Clear(BackColor);
        if (!Glow || Width < 2 || Height < 2 || BackColor != Theme.Back) return;
        using var path = new GraphicsPath();
        path.AddEllipse(Width * 0.2f, -Height * 0.65f, Width * 1.2f, Height * 1.4f);
        using var brush = new PathGradientBrush(path)
        {
            CenterColor = Theme.Alpha(Theme.Glow, 38),
            SurroundColors = new[] { Theme.Alpha(BackColor, 0) },
        };
        e.Graphics.FillPath(brush, path);
    }
}

class FlowSurface : FlowLayoutPanel
{
    public FlowSurface() => SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
}

class BadgeLabel : Label
{
    public BadgeLabel() => SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
        ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw | ControlStyles.SupportsTransparentBackColor, true);

    protected override void OnPaintBackground(PaintEventArgs e) =>
        e.Graphics.Clear(Parent?.BackColor ?? Theme.Back);

    protected override void OnPaint(PaintEventArgs e)
    {
        if (Width < 2 || Height < 2) return;
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        using var path = Theme.Rounded(new RectangleF(0.5f, 0.5f, Width - 1, Height - 1), 10);
        using var background = new SolidBrush(Theme.Mix(Theme.Back, Theme.Card, 0.62f));
        using var border = new Pen(Theme.Alpha(Theme.Border, 90));
        g.FillPath(background, path);
        g.DrawPath(border, path);
        TextRenderer.DrawText(g, Text, Font, ClientRectangle, ForeColor,
            TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis |
            TextFormatFlags.SingleLine | TextFormatFlags.NoPadding);
    }
}

// Freeze a visible content host while exchanging pages, then repaint the complete descendant tree once. Layout
// suspension alone does not stop the native child windows from painting the new Home over the outgoing Setup page.
sealed class PagePaint : IDisposable
{
    readonly Control host;
    [DllImport("user32.dll")] static extern IntPtr SendMessage(IntPtr hwnd, int msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] static extern bool RedrawWindow(IntPtr hwnd, IntPtr rect, IntPtr region, uint flags);
    public PagePaint(Control host)
    {
        this.host = host;
        host.SuspendLayout();
        if (host.IsHandleCreated) SendMessage(host.Handle, 0x000B, IntPtr.Zero, IntPtr.Zero);
    }
    public void Dispose()
    {
        host.ResumeLayout(true);
        if (!host.IsHandleCreated) return;
        SendMessage(host.Handle, 0x000B, (IntPtr)1, IntPtr.Zero);
        RedrawWindow(host.Handle, IntPtr.Zero, IntPtr.Zero, 0x0185); // invalidate, erase, all children, update now
    }
}

// A whole-row hit area and an explicit focus outline, rather than a tiny native checkbox with an invisible pad focus.
class ChoiceBox : CheckBox
{
    public ChoiceBox()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
        MinimumSize = new Size(0, 42);
        Cursor = Cursors.Hand;
    }
    public override Size GetPreferredSize(Size proposedSize)
    {
        var text = TextRenderer.MeasureText(Text, Font);
        return new Size(text.Width + 48, Math.Max(42, text.Height + 16));
    }
    protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Invalidate(); }
    protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Invalidate(); }
    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent?.BackColor ?? Theme.Card);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        using var path = Theme.Rounded(new RectangleF(1, Height / 2f - 11, 22, 22), 6);
        using (var b = new SolidBrush(Checked ? Theme.Accent : Theme.Field)) g.FillPath(b, path);
        using (var edge = new Pen(Theme.Border)) g.DrawPath(edge, path);
        if (Checked)
        {
            using var pen = new Pen(Color.White, 2f) { StartCap = LineCap.Round, EndCap = LineCap.Round };
            g.DrawLines(pen, new[] { new PointF(6, Height / 2f), new PointF(10, Height / 2f + 4), new PointF(18, Height / 2f - 5) });
        }
        TextRenderer.DrawText(g, Text, Font, new Rectangle(34, 0, Width - 36, Height), Enabled ? Theme.Text : Theme.Muted,
                              TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
        if (Focused && Pad.Active)
        {
            using var ring = Theme.Rounded(new RectangleF(0, 0, Width - 1, Height - 1), 8);
            using var pen = new Pen(Theme.Accent2, 2f);
            g.DrawPath(pen, ring);
        }
    }
}

// A rounded progress bar in the accent colour (the system one ignores colours under visual styles).
class Bar : Control
{
    int value;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int Value { get => value; set { this.value = Math.Clamp(value, 0, 100); Invalidate(); } }
    public Bar()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
        Height = 8;
        Dock = DockStyle.Top;
    }
    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.Clear(Parent?.BackColor ?? Theme.Card);
        using var track = Theme.Rounded(new RectangleF(0, 0, Width - 1, Height - 1), Height / 2f);
        using var tb = new SolidBrush(Theme.Field);
        g.FillPath(tb, track);
        if (value <= 0) return;
        float w = Math.Max(Height, (Width - 1) * value / 100f);
        using var fill = Theme.Rounded(new RectangleF(0, 0, w, Height - 1), Height / 2f);
        using var fb = new LinearGradientBrush(new RectangleF(0, 0, Math.Max(1, w), Height), Theme.Accent,
                                               Theme.Mix(Theme.Accent, Color.White, 0.25f), 0f);
        g.FillPath(fb, fill);
    }
}

# CaihongBrightness.ps1 - Touch-friendly Windows 11 Taskbar Brightness Slider
# Controls OPD2404 Dual-KTZ8866 hardware backlight directly via \\.\CaihongBacklight IOCTL.
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

[StructLayout(LayoutKind.Sequential)]
public struct CaihongBlReq {
    public uint Magic;
    public uint Cmd;
    public int  Value;
    public uint Percent;
    public uint PowerOn;
    public int  Status;
}

public static class CaihongBlApi {
    [DllImport("kernel32.dll", SetLastError=true, CharSet=CharSet.Unicode)]
    static extern IntPtr CreateFile(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool DeviceIoControl(IntPtr h, uint code, ref CaihongBlReq inBuf, int inSz, ref CaihongBlReq outBuf, int outSz, out uint ret, IntPtr ov);
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool CloseHandle(IntPtr h);

    public static int GetPercent() {
        IntPtr h = CreateFile(@"\\.\CaihongBacklight", 0xC0000000u, 3u, IntPtr.Zero, 3u, 0u, IntPtr.Zero);
        if (h == new IntPtr(-1)) return 50;
        try {
            CaihongBlReq r = new CaihongBlReq { Magic = 0x4341424Cu, Cmd = 1 };
            uint ret;
            if (DeviceIoControl(h, 0x00292404u, ref r, Marshal.SizeOf(typeof(CaihongBlReq)), ref r, Marshal.SizeOf(typeof(CaihongBlReq)), out ret, IntPtr.Zero))
                return (int)r.Percent;
            return 50;
        } finally { CloseHandle(h); }
    }

    public static void SetPercent(int pct) {
        if (pct < 5) pct = 5;
        if (pct > 100) pct = 100;
        IntPtr h = CreateFile(@"\\.\CaihongBacklight", 0xC0000000u, 3u, IntPtr.Zero, 3u, 0u, IntPtr.Zero);
        if (h == new IntPtr(-1)) return;
        try {
            CaihongBlReq r = new CaihongBlReq { Magic = 0x4341424Cu, Cmd = 3, Value = pct };
            uint ret;
            DeviceIoControl(h, 0x00292404u, ref r, Marshal.SizeOf(typeof(CaihongBlReq)), ref r, Marshal.SizeOf(typeof(CaihongBlReq)), out ret, IntPtr.Zero);
        } finally { CloseHandle(h); }
    }
}
"@

# Single-instance mutex
$createdNew = $false
$mutex = New-Object System.Threading.Mutex($true, "Global\CaihongBrightnessTray", [ref]$createdNew)
if (-not $createdNew) { exit 0 }

# Draw crisp 32x32 sun icon
$bmp = New-Object System.Drawing.Bitmap(32, 32)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.Clear([System.Drawing.Color]::Transparent)
$pen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(255, 255, 215, 64), 2.4)
$brush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(255, 255, 215, 64))
$g.FillEllipse($brush, 10, 10, 12, 12)
for ($i = 0; $i -lt 8; $i++) {
    $ang = $i * [Math]::PI / 4.0
    $x1 = [float](16 + [Math]::Cos($ang) * 9.5)
    $y1 = [float](16 + [Math]::Sin($ang) * 9.5)
    $x2 = [float](16 + [Math]::Cos($ang) * 14.0)
    $y2 = [float](16 + [Math]::Sin($ang) * 14.0)
    $g.DrawLine($pen, $x1, $y1, $x2, $y2)
}
$g.Dispose()
$sunIcon = [System.Drawing.Icon]::FromHandle($bmp.GetHicon())

$form = New-Object System.Windows.Forms.Form
$form.Text = "屏幕亮度"
$form.FormBorderStyle = [System.Windows.Forms.FormBorderStyle]::None
$form.StartPosition = [System.Windows.Forms.FormStartPosition]::Manual
$form.TopMost = $true
$form.ShowInTaskbar = $false
$form.Size = New-Object System.Drawing.Size(360, 138)
$form.BackColor = [System.Drawing.Color]::FromArgb(32, 32, 36)
$form.ForeColor = [System.Drawing.Color]::White

$lbl = New-Object System.Windows.Forms.Label
$lbl.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 11, [System.Drawing.FontStyle]::Bold)
$lbl.Location = New-Object System.Drawing.Point(18, 14)
$lbl.Size = New-Object System.Drawing.Size(324, 26)
$lbl.Text = "屏幕亮度：50%"
$form.Controls.Add($lbl)

$tb = New-Object System.Windows.Forms.TrackBar
$tb.Minimum = 5
$tb.Maximum = 100
$tb.TickFrequency = 10
$tb.LargeChange = 10
$tb.Location = New-Object System.Drawing.Point(14, 44)
$tb.Size = New-Object System.Drawing.Size(332, 42)
$tb.BackColor = $form.BackColor
$form.Controls.Add($tb)

$updating = $false
$tb.Add_Scroll({
    if (-not $script:updating) {
        $v = $tb.Value
        $lbl.Text = "屏幕亮度：$v%"
        [CaihongBlApi]::SetPercent($v)
    }
})

$presets = @(20, 45, 70, 100)
for ($i = 0; $i -lt $presets.Count; $i++) {
    $p = $presets[$i]
    $btn = New-Object System.Windows.Forms.Button
    $btn.Text = "$p%"
    $btn.Tag = $p
    $btn.FlatStyle = [System.Windows.Forms.FlatStyle]::Flat
    $btn.BackColor = [System.Drawing.Color]::FromArgb(52, 52, 58)
    $btn.ForeColor = [System.Drawing.Color]::White
    $btn.FlatAppearance.BorderSize = 0
    $btn.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9.5)
    $btn.Size = New-Object System.Drawing.Size(74, 32)
    $btn.Location = New-Object System.Drawing.Point((18 + $i * 82), 92)
    $btn.Add_Click({
        $v = [int]$this.Tag
        $script:updating = $true
        $tb.Value = $v
        $script:updating = $false
        $lbl.Text = "屏幕亮度：$v%"
        [CaihongBlApi]::SetPercent($v)
    })
    $form.Controls.Add($btn)
}

$form.Add_Deactivate({ $form.Hide() })

$tray = New-Object System.Windows.Forms.NotifyIcon
$tray.Icon = $sunIcon
$tray.Text = "一加平板 Pro 屏幕亮度调节"
$tray.Visible = $true

$menu = New-Object System.Windows.Forms.ContextMenuStrip
$itemExit = $menu.Items.Add("退出亮度托盘")
$itemExit.Add_Click({
    $tray.Visible = $false
    [System.Windows.Forms.Application]::Exit()
})
$tray.ContextMenuStrip = $menu

$showPopup = {
    if ($form.Visible) {
        $form.Hide()
        return
    }
    $cur = [CaihongBlApi]::GetPercent()
    if ($cur -lt 5) { $cur = 5 }
    if ($cur -gt 100) { $cur = 100 }
    $script:updating = $true
    $tb.Value = $cur
    $script:updating = $false
    $lbl.Text = "屏幕亮度：$cur%"
    $wa = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
    $form.Location = New-Object System.Drawing.Point(($wa.Right - $form.Width - 16), ($wa.Bottom - $form.Height - 16))
    $form.Show()
    $form.Activate()
}

$tray.Add_MouseClick({
    param($s, $e)
    if ($e.Button -eq [System.Windows.Forms.MouseButtons]::Left) { & $showPopup }
})

[System.Windows.Forms.Application]::Run()
$tray.Dispose()
$mutex.ReleaseMutex()

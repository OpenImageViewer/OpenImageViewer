param([Parameter(Mandatory)][string]$Executable)
$exe=(Resolve-Path -LiteralPath $Executable).Path
Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class MenuProbe {
public delegate bool E(IntPtr h, IntPtr p);
[DllImport("user32")] public static extern bool EnumWindows(E cb, IntPtr p);
[DllImport("user32")] public static extern bool EnumChildWindows(IntPtr h,E cb,IntPtr p);
[DllImport("user32")] public static extern uint GetWindowThreadProcessId(IntPtr h,out uint p);
[DllImport("user32")] public static extern int GetWindowText(IntPtr h,StringBuilder s,int n);
[DllImport("user32")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
[DllImport("user32")] public static extern bool IsWindowVisible(IntPtr h);
public static string Run(uint pid,bool press) { var b=new StringBuilder(); EnumWindows((h,p)=>{uint id;GetWindowThreadProcessId(h,out id);if(id!=pid||!IsWindowVisible(h))return true;var t=new StringBuilder(256);GetWindowText(h,t,256);b.AppendLine(t.ToString());if(press)EnumChildWindows(h,(c,q)=>{if(IsWindowVisible(c))PostMessage(c,0x204,(IntPtr)2,(IntPtr)0x00640064);return true;},IntPtr.Zero);return true;},IntPtr.Zero);return b.ToString();}
}
'@
$p=Start-Process $exe -WorkingDirectory (Split-Path $exe) -PassThru
try { Start-Sleep -Seconds 3
[void][MenuProbe]::Run($p.Id,$true)
Start-Sleep -Milliseconds 850
if (([MenuProbe]::Run($p.Id,$false) -split '\r?\n') -notcontains 'Menu') {
    throw 'Holding the right button on the canvas did not open the LWS menu window.'
}
} finally { if (!$p.HasExited) { Stop-Process -Id $p.Id } }

# The committed memory of a running process, region by region (a VMMap-style view, read-only): totals by kind
# (private / mapped / image), private memory by allocation (an allocation base and what VirtualAlloc'd it - a heap
# segment, a heap's large block, a thread stack, or other: a driver's or our own VirtualAlloc), and the largest
# allocations. Run it against a game that is running (it only reads the other process's address space).
#
#   powershell -NoProfile -File tools/game/memory_regions.ps1 -ProcessId <pid> [-Top 40]
#   powershell -NoProfile -File tools/game/memory_regions.ps1 -Name thug2-decomp [-Top 40]
param(
    [int]$ProcessId = 0,
    [string]$Name = "",
    [int]$Top = 40
)

$ErrorActionPreference = "Stop"
if ($ProcessId -eq 0) {
    if ($Name -eq "") { throw "give -ProcessId or -Name" }
    $found = @(Get-Process -Name $Name)
    if ($found.Count -ne 1) { throw "$($found.Count) processes named $Name - give -ProcessId" }
    $ProcessId = $found[0].Id
}

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class MemoryRegions {
    [StructLayout(LayoutKind.Sequential)]
    public struct MBI {
        public ulong BaseAddress; public ulong AllocationBase; public uint AllocationProtect; public uint Align1;
        public ulong RegionSize; public uint State; public uint Protect; public uint Type; public uint Align2;
    }
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] static extern UIntPtr VirtualQueryEx(IntPtr h, UIntPtr at, out MBI info, UIntPtr size);
    [DllImport("kernel32.dll")] static extern bool ReadProcessMemory(IntPtr h, UIntPtr at, byte[] buffer, UIntPtr size, out UIntPtr read);
    [DllImport("psapi.dll", CharSet = CharSet.Unicode)] static extern uint GetMappedFileNameW(IntPtr h, UIntPtr at, StringBuilder name, uint size);

    const uint MEM_COMMIT = 0x1000, MEM_PRIVATE = 0x20000, MEM_MAPPED = 0x40000, MEM_IMAGE = 0x1000000, PAGE_GUARD = 0x100;

    public class Allocation {
        public ulong Base; public ulong Committed; public ulong Reserved; public bool Guard; public uint Protect; public string Kind = "";
    }

    static uint U32(byte[] b, int at) { return BitConverter.ToUInt32(b, at); }
    // Whether `p` is inside a private allocation (a list entry of a heap's own blocks points into one).
    static bool Inside(List<ulong> bases, Dictionary<ulong, Allocation> all, ulong p) {
        if (p == 0) return false;
        int i = bases.BinarySearch(p);
        if (i < 0) i = ~i - 1;
        if (i < 0) return false;
        var a = all[bases[i]];
        return p < a.Base + a.Reserved;
    }

    public static string Report(int pid, int top) {
        IntPtr h = OpenProcess(0x0410, false, pid); // PROCESS_QUERY_INFORMATION | PROCESS_VM_READ
        if (h == IntPtr.Zero) return "can't open process " + pid;
        var sb = new StringBuilder();
        ulong priv = 0, mapped = 0, image = 0;
        var allocations = new Dictionary<ulong, Allocation>();
        var mappedFiles = new Dictionary<string, ulong>();
        var imageFiles = new Dictionary<string, ulong>();
        ulong at = 0;
        MBI info;
        while (VirtualQueryEx(h, (UIntPtr)at, out info, (UIntPtr)Marshal.SizeOf(typeof(MBI))) != UIntPtr.Zero) {
            if (info.State == MEM_COMMIT) {
                if (info.Type == MEM_PRIVATE) priv += info.RegionSize;
                else if (info.Type == MEM_MAPPED || info.Type == MEM_IMAGE) {
                    if (info.Type == MEM_MAPPED) mapped += info.RegionSize; else image += info.RegionSize;
                    var name = new StringBuilder(512);
                    GetMappedFileNameW(h, (UIntPtr)info.BaseAddress, name, 512);
                    string key = name.Length > 0 ? name.ToString() : "(pagefile-backed section)";
                    var files = info.Type == MEM_MAPPED ? mappedFiles : imageFiles;
                    ulong sum; files.TryGetValue(key, out sum); files[key] = sum + info.RegionSize;
                }
            }
            if (info.Type == MEM_PRIVATE && info.State != 0x10000) { // (not free)
                Allocation a;
                if (!allocations.TryGetValue(info.AllocationBase, out a)) {
                    a = new Allocation { Base = info.AllocationBase };
                    allocations[info.AllocationBase] = a;
                }
                a.Reserved += info.RegionSize;
                if (info.State == MEM_COMMIT) { a.Committed += info.RegionSize; a.Protect = info.Protect; }
                if ((info.Protect & PAGE_GUARD) != 0) a.Guard = true;
            }
            ulong next = info.BaseAddress + info.RegionSize;
            if (next <= at) break;
            at = next;
        }
        // What made each private allocation, from its first bytes: an NT heap's segment (its signature 0xFFEEFFEE at
        // +0x10), a heap's large block (VirtualAlloc'd by the heap: a list entry, then the sizes), a stack (a guard page).
        var bases = new List<ulong>(allocations.Keys);
        bases.Sort();
        var buffer = new byte[0x80];
        foreach (var a in allocations.Values) {
            UIntPtr read;
            string kind = "other";
            if (a.Guard) kind = "stack";
            else if (a.Committed > 0 && ReadProcessMemory(h, (UIntPtr)a.Base, buffer, (UIntPtr)buffer.Length, out read)) {
                if (U32(buffer, 0x10) == 0xFFEEFFEE) kind = "heap segment";
                else if (U32(buffer, 0x08) == 0xFFEEFFEE) kind = "heap segment";
                else {
                    ulong flink = BitConverter.ToUInt64(buffer, 0), blink = BitConverter.ToUInt64(buffer, 8);
                    if (Inside(bases, allocations, flink) && Inside(bases, allocations, blink)) kind = "heap large block";
                }
            }
            a.Kind = kind;
        }
        Func<ulong, string> mb = v => (v / 1048576.0).ToString("0.0") + " MB";
        sb.AppendLine("process " + pid + ": committed private " + mb(priv) + ", mapped " + mb(mapped) + ", image " + mb(image));
        var byKind = new Dictionary<string, ulong[]>();
        foreach (var a in allocations.Values) {
            ulong[] v; if (!byKind.TryGetValue(a.Kind, out v)) { v = new ulong[3]; byKind[a.Kind] = v; }
            v[0] += a.Committed; v[1] += 1; v[2] += a.Reserved;
        }
        sb.AppendLine("private by kind:");
        var kinds = new List<KeyValuePair<string, ulong[]>>(byKind);
        kinds.Sort((x, y) => y.Value[0].CompareTo(x.Value[0]));
        foreach (var k in kinds) sb.AppendLine("  " + k.Key + ": " + mb(k.Value[0]) + " committed in " + k.Value[1] + " allocations (" + mb(k.Value[2]) + " reserved)");
        // By protection: write-combined (0x400 with read-write, 0x404) is what a graphics driver maps for the CPU to
        // write and the GPU to read - host-visible device memory, not the game's own heap.
        var byProtect = new SortedDictionary<uint, ulong[]>();
        foreach (var a in allocations.Values) {
            if (a.Committed == 0) continue;
            ulong[] v; if (!byProtect.TryGetValue(a.Protect, out v)) { v = new ulong[2]; byProtect[a.Protect] = v; }
            v[0] += a.Committed; v[1] += 1;
        }
        sb.AppendLine("private by protection (0x404: write-combined - a graphics driver's host-visible memory):");
        foreach (var b in byProtect) sb.AppendLine("  0x" + b.Key.ToString("X") + ": " + b.Value[1] + " allocations, " + mb(b.Value[0]));
        var bySize = new SortedDictionary<ulong, ulong[]>();
        foreach (var a in allocations.Values) {
            if (a.Committed == 0) continue;
            ulong bucket = 1; while (bucket < a.Committed) bucket <<= 1;
            ulong[] v; if (!bySize.TryGetValue(bucket, out v)) { v = new ulong[2]; bySize[bucket] = v; }
            v[0] += a.Committed; v[1] += 1;
        }
        sb.AppendLine("private allocations by size (up to):");
        foreach (var b in bySize) sb.AppendLine("  " + (b.Key < 1048576 ? (b.Key / 1024) + " KB" : mb(b.Key)) + ": " + b.Value[1] + " allocations, " + mb(b.Value[0]));
        var list = new List<Allocation>(allocations.Values);
        list.Sort((x, y) => y.Committed.CompareTo(x.Committed));
        sb.AppendLine("largest private allocations:");
        for (int i = 0; i < Math.Min(top, list.Count); ++i) {
            var a = list[i];
            sb.AppendLine("  0x" + a.Base.ToString("X12") + " " + mb(a.Committed) + " (of " + mb(a.Reserved) + ") protect 0x" + a.Protect.ToString("X") + " " + a.Kind);
        }
        sb.AppendLine("mapped files:");
        var mf = new List<KeyValuePair<string, ulong>>(mappedFiles);
        mf.Sort((x, y) => y.Value.CompareTo(x.Value));
        for (int i = 0; i < Math.Min(top, mf.Count); ++i) sb.AppendLine("  " + mb(mf[i].Value) + " " + mf[i].Key);
        CloseHandle(h);
        return sb.ToString();
    }
}
'@

[MemoryRegions]::Report($ProcessId, $Top)

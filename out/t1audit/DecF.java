// Round T1AUDIT: decompiles the functions listed (addresses, or @file with one a line) into <out folder>/<address>.c
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import java.io.*;
import java.nio.file.*;
import java.util.*;
public class DecF extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        List<String> addrs = new ArrayList<>();
        for (int i = 1; i < args.length; i++) {
            if (args[i].startsWith("@")) addrs.addAll(Files.readAllLines(Paths.get(args[i].substring(1))));
            else addrs.add(args[i]);
        }
        DecompInterface d = new DecompInterface(); d.openProgram(currentProgram);
        for (String a : addrs) {
            a = a.trim(); if (a.isEmpty()) continue;
            Function f = getFunctionAt(toAddr(a));
            if (f == null) f = getFunctionContaining(toAddr(a));
            if (f == null) { println("NOFUNC " + a); continue; }
            File out = new File(args[0], a.toLowerCase().replace("0x", "") + ".c");
            if (out.exists()) continue;
            DecompileResults r = d.decompileFunction(f, 120, monitor);
            String c = r.getDecompiledFunction() == null ? "FAILED " + r.getErrorMessage() : r.getDecompiledFunction().getC();
            Files.write(out.toPath(), ("// " + f.getEntryPoint() + "\n" + c).getBytes("UTF-8"));
        }
    }
}

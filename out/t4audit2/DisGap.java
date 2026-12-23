// Round T4AUDIT2: code Ghidra's analysis left undisassembled. DisGap <out folder> <from> <to> [<from> <to>...]: from the first byte
// that isn't padding (0xCC / 0x90), disassembles, makes a function, writes <address>.c (decompile) and <address>.asm,
// then goes on after that function's body until <to>. In memory only (run with -readOnly).
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import java.io.*;
import java.nio.file.*;
public class DisGap extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        DecompInterface d = new DecompInterface(); d.openProgram(currentProgram);
        for (int p = 1; p + 1 < args.length; p += 2) {
        Address a = toAddr(args[p]), end = toAddr(args[p + 1]);
        while (a.compareTo(end) < 0) {
            int b = getByte(a) & 0xff;
            if (b == 0xCC || b == 0x90) { a = a.add(1); continue; }
            Function f = getFunctionContaining(a);
            if (f == null) {
                new DisassembleCommand(a, null, true).applyTo(currentProgram, monitor);
                f = createFunction(a, null);
            }
            if (f == null) { println("NOFUNC " + a); a = a.add(1); continue; }
            StringBuilder s = new StringBuilder();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) { Instruction i = it.next(); s.append(i.getAddress()).append(' ').append(i).append('\n'); }
            String name = a.toString();
            Files.write(new File(args[0], name + ".asm").toPath(), s.toString().getBytes("UTF-8"));
            DecompileResults r = d.decompileFunction(f, 180, monitor);
            String c = r.getDecompiledFunction() == null ? "FAILED " + r.getErrorMessage() : r.getDecompiledFunction().getC();
            Files.write(new File(args[0], name + ".c").toPath(), ("// " + a + "\n" + c).getBytes("UTF-8"));
            println("FUNC " + a + " to " + f.getBody().getMaxAddress());
            a = f.getBody().getMaxAddress().add(1);
        }
        }
    }
}

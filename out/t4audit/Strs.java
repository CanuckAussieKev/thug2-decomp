// Round T4AUDIT: the text each function's instructions refer to (an ASCII string of 3+ characters at a referenced
// address). Args: <output file>. Lines: <function> <instruction> <text>
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.mem.*;
import java.io.*;
public class Strs extends GhidraScript {
    public void run() throws Exception {
        PrintWriter w = new PrintWriter(new BufferedWriter(new FileWriter(getScriptArgs()[0])));
        Memory mem = currentProgram.getMemory();
        FunctionIterator fi = currentProgram.getFunctionManager().getFunctions(true);
        while (fi.hasNext()) {
            Function f = fi.next();
            if (f.isExternal() || f.isThunk()) continue;
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                Instruction ins = it.next();
                for (Reference r : ins.getReferencesFrom()) {
                    Address to = r.getToAddress();
                    if (!to.isMemoryAddress() || r.getReferenceType().isFlow()) continue;
                    MemoryBlock b = mem.getBlock(to);
                    if (b == null || !b.isInitialized()) continue;
                    StringBuilder sb = new StringBuilder();
                    try {
                        for (int i = 0; i < 120; i++) {
                            byte c = mem.getByte(to.add(i));
                            if (c == 0) break;
                            if (c < 0x20 || c > 0x7e) { sb.setLength(0); break; }
                            sb.append((char) c);
                        }
                    } catch (Exception e) { sb.setLength(0); }
                    if (sb.length() >= 3) w.println(f.getEntryPoint() + "\t" + ins.getAddress() + "\t" + sb);
                }
            }
        }
        w.close();
    }
}

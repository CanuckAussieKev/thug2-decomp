// Round T1AUDIT: every function's instructions as text lines, with scalars, call targets and the float / double a
// memory operand reads from read-only data. Args: <output file>
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.scalar.Scalar;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.mem.*;
import java.io.*;

public class Dump extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        PrintWriter w = new PrintWriter(new BufferedWriter(new FileWriter(args[0])));
        Memory mem = currentProgram.getMemory();
        FunctionIterator fi = currentProgram.getFunctionManager().getFunctions(true);
        while (fi.hasNext()) {
            Function f = fi.next();
            if (f.isExternal() || f.isThunk()) continue;
            w.println("F " + f.getEntryPoint() + " " + f.getBody().getNumAddresses());
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                Instruction ins = it.next();
                StringBuilder sb = new StringBuilder();
                sb.append("I ").append(ins.getAddress()).append(" ").append(ins.toString());
                String text = ins.toString();
                for (Reference r : ins.getReferencesFrom()) {
                    Address to = r.getToAddress();
                    if (r.getReferenceType().isCall()) { sb.append(" |C:").append(to); continue; }
                    if (r.getReferenceType().isJump()) { sb.append(" |J:").append(to); continue; }
                    if (!to.isMemoryAddress()) continue;
                    MemoryBlock b = mem.getBlock(to);
                    if (b == null) continue;
                    sb.append(" |R:").append(to).append(b.isWrite() ? "w" : "r");
                    if (r.getReferenceType().isRead() && b.isInitialized()) {
                        try {
                            if ((text.contains("qword ptr") || text.contains("double ptr"))) sb.append(" |D:").append(Double.longBitsToDouble(mem.getLong(to)));
                            else if ((text.contains("dword ptr") || text.contains("float ptr")) && !b.isWrite()) sb.append(" |V:").append(Float.intBitsToFloat(mem.getInt(to))).append("/").append(Integer.toHexString(mem.getInt(to)));
                        } catch (Exception e) { }
                    }
                }
                w.println(sb);
            }
        }
        w.close();
    }
}

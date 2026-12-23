import ghidra.app.script.GhidraScript;
import ghidra.program.model.symbol.*;
import ghidra.program.model.listing.*;
public class Imp extends GhidraScript {
    public void run() throws Exception {
        SymbolIterator it = currentProgram.getSymbolTable().getAllSymbols(true);
        while (it.hasNext()) {
            Symbol s = it.next();
            for (String a : getScriptArgs()) if (s.getName().toLowerCase().contains(a.toLowerCase())) {
                println("SYM " + s.getName() + " " + s.getAddress());
                for (Reference r : getReferencesTo(s.getAddress())) {
                    Function f = getFunctionContaining(r.getFromAddress());
                    println("  REF " + r.getFromAddress() + " in " + (f == null ? "?" : f.getEntryPoint().toString()));
                }
            }
        }
    }
}

// Java version of FindBytes.py (headless Ghidra here has no PyGhidra): every address of each hex byte pattern in
// executable memory, with the containing function.
//   re\gh.ps1 FindBytesJ.java "<out_file> ff9038010000 [more patterns]"
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.mem.MemoryBlock;

import java.io.PrintWriter;

public class FindBytesJ extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        final boolean dataToo = args[0].endsWith(".data.txt");
        try (PrintWriter out = new PrintWriter(args[0])) {
            for (int a = 1; a < args.length; ++a) {
                String hx = args[a];
                byte[] pat = new byte[hx.length() / 2];
                for (int i = 0; i < pat.length; ++i) pat[i] = (byte) Integer.parseInt(hx.substring(i * 2, i * 2 + 2), 16);
                out.println("## " + hx);
                for (MemoryBlock b : currentProgram.getMemory().getBlocks()) {
                    if (!b.isInitialized() || (!dataToo && !b.isExecute())) continue;
                    Address at = b.getStart();
                    while (at != null && at.compareTo(b.getEnd()) <= 0) {
                        Address hit = currentProgram.getMemory().findBytes(at, b.getEnd(), pat, null, true, monitor);
                        if (hit == null) break;
                        Function fn = getFunctionContaining(hit);
                        out.println(hit + "\t" + (fn == null ? "?" : fn.getName() + "@" + fn.getEntryPoint()));
                        at = hit.add(1);
                    }
                }
            }
        }
    }
}

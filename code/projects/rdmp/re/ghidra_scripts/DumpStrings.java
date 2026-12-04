// Printable ASCII strings (4+ characters) in an address range, with their addresses and the code that references them.
//   re\gh.ps1 DumpStrings.java "0x141cb9000 0x141cbc000"
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;

public class DumpStrings extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        Address from = toAddr(Long.parseUnsignedLong(args[0].replace("0x", ""), 16));
        Address to = toAddr(Long.parseUnsignedLong(args[1].replace("0x", ""), 16));
        StringBuilder cur = new StringBuilder();
        Address start = null;
        for (Address a = from; a.compareTo(to) < 0; a = a.add(1)) {
            byte b;
            try { b = getByte(a); } catch (Exception e) { b = 0; }
            if (b >= 0x20 && b < 0x7f) {
                if (cur.length() == 0) start = a;
                cur.append((char) b);
                continue;
            }
            if (b == 0 && cur.length() >= 4) {
                StringBuilder refs = new StringBuilder();
                int n = 0;
                for (Reference r : getReferencesTo(start)) {
                    Function f = getFunctionContaining(r.getFromAddress());
                    refs.append(" ").append(f == null ? r.getFromAddress().toString() : f.getName());
                    if (++n >= 4) break;
                }
                println(start + " \"" + cur + "\"" + (n > 0 ? " <-" + refs : ""));
            }
            cur.setLength(0);
        }
    }
}

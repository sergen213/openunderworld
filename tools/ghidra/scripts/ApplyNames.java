// Apply names from CSVs: address,name,confidence,evidence (header line, '#' comments).
// Code addresses get a function (created if missing) renamed to <name>; data addresses get a label (so does a kName table in the code section).
// A name "A::B::m" puts the symbol into the namespace "A__B" (the same namespace ExportRtti gives the class's
// vftable label) under the name "m". Every applied address gets a plate comment "OU name [confidence]: evidence".
// Idempotent. Args: one or more CSV paths, applied in order (a later file overrides an earlier one at the same
// address, so pass the generated tru_gog_*.csv first and the curated tru_gog.csv last).
// @category OpenUnderworld
import java.io.File;
import java.nio.file.Files;
import java.util.LinkedHashMap;
import java.util.Map;

import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.CodeUnit;
import ghidra.program.model.listing.Function;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.Namespace;
import ghidra.program.model.symbol.SourceType;
import ghidra.program.model.symbol.Symbol;
import ghidra.util.exception.DuplicateNameException;

public class ApplyNames extends GhidraScript {
    @Override
    protected void run() throws Exception {
        Map<Long, String[]> rows = new LinkedHashMap<>();
        int bad = 0;
        for (String path : getScriptArgs()) {
            boolean header = true;
            for (String line : Files.readAllLines(new File(path).toPath())) {
                if (header) {
                    header = false;
                    continue;
                }
                if (line.isBlank() || line.startsWith("#")) {
                    continue;
                }
                String[] f = line.split(",", 4);
                if (f.length < 4) {
                    printerr("ApplyNames: bad line: " + line);
                    bad++;
                    continue;
                }
                rows.put(Long.parseLong(f[0].trim().replaceFirst("^0x", ""), 16), f);
            }
        }
        int funcs = 0, labels = 0, renamed = 0;
        Namespace global = currentProgram.getGlobalNamespace();
        for (Map.Entry<Long, String[]> e : rows.entrySet()) {
            monitor.checkCancelled();
            String[] f = e.getValue();
            Address a = toAddr(e.getKey());
            String full = f[1].trim();
            String note = "OU " + full + " [" + f[2].trim() + "]: " + f[3].trim().replaceAll("^\"|\"$", "");
            int cut = full.lastIndexOf("::");
            String name = cut < 0 ? full : full.substring(cut + 2);
            Namespace ns = cut < 0 ? global : currentProgram.getSymbolTable().getOrCreateNameSpace(global,
                full.substring(0, cut).replace("::", "__"), SourceType.USER_DEFINED);
            MemoryBlock b = currentProgram.getMemory().getBlock(a);
            if (b == null) {
                printerr("ApplyNames: unmapped " + a);
                bad++;
                continue;
            }
            // a jump or index table (kName) inside the code section is data: a label, not a function
            if (b.isExecute() && !name.matches("k[A-Z].*")) {
                Function fn = getFunctionAt(a);
                if (fn == null) {
                    if (getInstructionAt(a) == null) {
                        new DisassembleCommand(a, null, true).applyTo(currentProgram, monitor);
                    }
                    fn = createFunction(a, null);
                }
                if (fn == null) {
                    printerr("ApplyNames: cannot create function at " + a);
                    bad++;
                    continue;
                }
                try {
                    fn.getSymbol().setNameAndNamespace(name, ns, SourceType.USER_DEFINED);
                }
                catch (DuplicateNameException x) {
                    fn.getSymbol().setNameAndNamespace(name + "_" + a, ns, SourceType.USER_DEFINED);
                    renamed++;
                }
                funcs++;
            }
            else {
                Symbol s = currentProgram.getSymbolTable().createLabel(a, name, ns, SourceType.USER_DEFINED);
                s.setPrimary();
                labels++;
            }
            currentProgram.getListing().setComment(a, CodeUnit.PLATE_COMMENT, note);
        }
        println("ApplyNames: " + funcs + " functions, " + labels + " labels, " + renamed +
            " duplicate names suffixed, " + bad + " errors from " + getScriptArgs().length + " files");
    }
}

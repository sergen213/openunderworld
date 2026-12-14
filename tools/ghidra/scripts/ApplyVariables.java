// Apply only reviewed variables at the recorded parameter storage or local definition.
// @category OpenUnderworld
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.*;
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.program.model.pcode.HighFunctionDBUtil;
import ghidra.program.model.pcode.HighSymbol;
import ghidra.program.model.symbol.SourceType;

public class ApplyVariables extends GhidraScript {
    @Override
    protected void run() throws Exception {
        Map<Long, List<String[]>> rows = new LinkedHashMap<>();
        for (String line : Files.readAllLines(Path.of(getScriptArgs()[0]))) {
            if (line.startsWith("#") || line.startsWith("address,") || line.isBlank()) continue;
            String[] f = line.split(",", 6);
            if (f.length != 6 || !f[4].matches("[A-Za-z_][A-Za-z_0-9]*") || f[5].isBlank())
                throw new IllegalArgumentException("Bad variable row " + line);
            rows.computeIfAbsent(Long.decode(f[0]), k -> new ArrayList<>()).add(f);
        }
        int named = 0, kept = 0, skipped = 0;
        DecompInterface api = new DecompInterface();
        try {
            if (!api.openProgram(currentProgram)) throw new IllegalStateException(api.getLastMessage());
            for (var entry : rows.entrySet()) {
                monitor.checkCancelled();
                var fn = getFunctionAt(toAddr(entry.getKey()));
                if (fn == null) throw new IllegalStateException("Unknown function " + entry.getKey());
                var result = api.decompileFunction(fn, 60, monitor);
                if (!result.decompileCompleted()) throw new IllegalStateException(result.getErrorMessage());
                List<HighSymbol> symbols = new ArrayList<>();
                result.getHighFunction().getLocalSymbolMap().getSymbols().forEachRemaining(symbols::add);
                for (String[] f : entry.getValue()) {
                    // Ghidra can assign a different hash to a temporary once its name is saved.
                    if (symbols.stream().anyMatch(s -> s.getName().equals(f[4]) &&
                        Objects.toString(s.getPCAddress(), "-").equals(f[2]))) { kept++; continue; }
                    var matches = symbols.stream().filter(s -> s.getStorage().toString().equals(f[1]) &&
                        Objects.toString(s.getPCAddress(), "-").equals(f[2])).toList();
                    if (matches.size() != 1 || matches.get(0).getStorage().isAutoStorage() ||
                        !matches.get(0).getName().equals(f[3])) {
                        println("Unchanged " + fn.getName() + " " + f[4] + " (storage or name differs)");
                        skipped++;
                        continue;
                    }
                    // A parameter commit can also install its inferred siblings. Only the explicit
                    // arguments of reviewed signatures are listed, never an automatic 'this'.
                    HighFunctionDBUtil.updateDBVariable(matches.get(0), f[4], null, SourceType.USER_DEFINED);
                    named++;
                }
            }
        } finally { api.dispose(); }
        println("ApplyVariables: " + named + " renamed, " + kept + " already named, " + skipped + " skipped");
    }
}

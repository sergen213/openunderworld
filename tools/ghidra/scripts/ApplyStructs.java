// Build structure types from tru_gog_fields.csv (struct,offset,field,type,confidence,evidence) and apply them.
// - Every struct becomes a Structure with its fields at their offsets (size = end of the last field); a field that
//   would overlap the previous one is skipped and counted. Structs named like an RTTI class (cdc::Foo or Foo)
//   are created at the root category under the class namespace's name (cdc__Foo), the type Ghidra gives `this`
//   of __thiscall functions in a class namespace; that namespace is made a class and its functions whose own
//   calling-convention check says thiscall (functions.tsv `cc`) get __thiscall. Others go to /OpenUnderworld.
// - tru_gog_types.csv (address,struct,how,evidence): how = value (data of that type at the address), ptr
//   (pointer to it), extends:<Other> (also copy Other's fields the struct lacks; address "-").
// Args: fields CSV, types CSV, docs/re/db/functions.tsv. Idempotent (types are replaced).
// @category OpenUnderworld
import java.io.File;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;

import ghidra.app.script.GhidraScript;
import ghidra.app.util.NamespaceUtils;
import ghidra.program.model.address.Address;
import ghidra.program.model.data.*;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Namespace;
import ghidra.program.model.symbol.SourceType;
import ghidra.program.model.symbol.Symbol;
import ghidra.program.model.symbol.SymbolType;

public class ApplyStructs extends GhidraScript {
    private static final CategoryPath OU = new CategoryPath("/OpenUnderworld");

    private static DataType type(String t) {
        switch (t) {
            case "u8": return ByteDataType.dataType;
            case "s8": return SignedByteDataType.dataType;
            case "u16": return WordDataType.dataType;
            case "s16": return ShortDataType.dataType;
            case "u32": return DWordDataType.dataType;
            case "s32": return IntegerDataType.dataType;
            case "f32": return FloatDataType.dataType;
            case "f64": return DoubleDataType.dataType;
            case "ptr": return PointerDataType.dataType;
            case "vec3": return new ArrayDataType(FloatDataType.dataType, 3, 4);
            case "vec4": return new ArrayDataType(FloatDataType.dataType, 4, 4);
            case "mat4": return new ArrayDataType(FloatDataType.dataType, 16, 4);
            default: return null;
        }
    }

    @Override
    protected void run() throws Exception {
        String[] args = getScriptArgs();
        Map<String, TreeMap<Integer, String[]>> fields = new TreeMap<>();
        for (String line : Files.readAllLines(new File(args[0]).toPath())) {
            if (line.startsWith("#") || line.startsWith("struct,") || line.isBlank()) {
                continue;
            }
            String[] f = line.split(",", 6);
            fields.computeIfAbsent(f[0], k -> new TreeMap<>()).put(Integer.decode(f[1]), f);
        }
        List<String[]> types = new ArrayList<>();
        for (String line : Files.readAllLines(new File(args[1]).toPath())) {
            if (line.startsWith("#") || line.startsWith("address,") || line.isBlank()) {
                continue;
            }
            String[] f = line.split(",", 4);
            if (f[2].startsWith("extends:")) {
                TreeMap<Integer, String[]> base = fields.get(f[2].substring(8));
                TreeMap<Integer, String[]> mine = fields.computeIfAbsent(f[1], k -> new TreeMap<>());
                if (base != null) {
                    base.forEach(mine::putIfAbsent);
                }
            }
            else {
                types.add(f);
            }
        }
        Set<Long> thiscall = new HashSet<>();
        List<String> fl = Files.readAllLines(new File(args[2]).toPath());
        List<String> hdr = List.of(fl.get(0).split("\t"));
        int ccCol = hdr.indexOf("cc");
        for (String line : fl.subList(1, fl.size())) {
            String[] f = line.split("\t", -1);
            if (f[ccCol].equals("thiscall")) {
                thiscall.add(Long.parseLong(f[0], 16));
            }
        }

        DataTypeManager dtm = currentProgram.getDataTypeManager();
        Namespace global = currentProgram.getGlobalNamespace();
        Map<String, DataType> made = new HashMap<>();
        int nStructs = 0, nFields = 0, skipped = 0, classes = 0, cc = 0;
        for (Map.Entry<String, TreeMap<Integer, String[]>> e : fields.entrySet()) {
            String sname = e.getKey();
            String nsName = sname.replace("::", "__");
            Symbol nsSym = null;
            for (Symbol s : currentProgram.getSymbolTable().getSymbols(nsName, global)) {
                if (s.getSymbolType() == SymbolType.NAMESPACE || s.getSymbolType() == SymbolType.CLASS) {
                    nsSym = s;
                }
            }
            boolean isClass = nsSym != null && hasVftable(nsSym);
            CategoryPath cat = isClass ? CategoryPath.ROOT : OU;
            String tname = isClass ? nsName : sname.replace("::", "__");
            int size = 0;
            for (String[] f : e.getValue().values()) {
                DataType t = type(f[3]);
                size = Math.max(size, Integer.decode(f[1]) + (t == null ? 1 : t.getLength()));
            }
            size = (size + 3) & ~3;
            StructureDataType st = new StructureDataType(cat, tname, size, dtm);
            int end = 0;
            for (String[] f : e.getValue().values()) {
                int off = Integer.decode(f[1]);
                DataType t = type(f[3]);
                if (t == null) {
                    Integer next = e.getValue().higherKey(off);
                    int room = (next == null ? size : next) - off;
                    t = room >= 4 && off % 4 == 0 ? Undefined4DataType.dataType : Undefined1DataType.dataType;
                }
                if (off < end || off + t.getLength() > size) {
                    skipped++;
                    continue;
                }
                st.replaceAtOffset(off, t, t.getLength(), f[2], f[4] + ": " + f[5]);
                end = off + t.getLength();
                nFields++;
            }
            DataType dt = dtm.addDataType(st, DataTypeConflictHandler.REPLACE_HANDLER);
            made.put(sname, dt);
            nStructs++;
            if (isClass) {
                Namespace ns = (Namespace) nsSym.getObject();
                if (nsSym.getSymbolType() != SymbolType.CLASS) {
                    ns = NamespaceUtils.convertNamespaceToClass(ns);
                    classes++;
                }
                for (Function fn : currentProgram.getFunctionManager().getFunctions(true)) {
                    if (fn.getParentNamespace().equals(ns) && thiscall.contains(fn.getEntryPoint().getOffset()) &&
                        !"__thiscall".equals(fn.getCallingConventionName())) {
                        fn.setCallingConvention("__thiscall");
                        cc++;
                    }
                }
            }
        }
        int applied = 0;
        for (String[] f : types) {
            DataType dt = made.get(f[1]);
            if (dt == null) {
                printerr("ApplyStructs: no struct " + f[1]);
                continue;
            }
            Address a = toAddr(Long.decode(f[0]));
            DataType put = f[2].equals("ptr") ? new PointerDataType(dt) : dt;
            DataUtilities.createData(currentProgram, a, put, -1, DataUtilities.ClearDataMode.CLEAR_ALL_CONFLICT_DATA);
            applied++;
        }
        println("ApplyStructs: " + nStructs + " structures, " + nFields + " fields (" + skipped +
            " overlapping skipped), " + classes + " namespaces made classes, " + cc + " functions set __thiscall, " +
            applied + " globals typed");
    }

    private boolean hasVftable(Symbol ns) {
        for (Symbol s : currentProgram.getSymbolTable().getSymbols((Namespace) ns.getObject())) {
            if (s.getName().startsWith("vftable")) {
                return true;
            }
        }
        return false;
    }
}

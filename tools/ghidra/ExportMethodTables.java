// Export the COM-instance method tables from a Ghidra database.
//
// CppCall(obj, "GetCI") returns a Lua userdata whose methods are registered per
// class. This script walks every registration site in the program and dumps four
// tables that describe the native side of that surface, so the API map can be
// rebuilt offline instead of by hand.
//
// Three registration paths are understood (see docs/com-instance-surface.md):
//
//   A  class registrar   LEA RCX,[name] / CALL 0x140565F50 (descriptor)
//                        / LEA R9,[handler] / CALL 0x140558350
//   B  framework reg.    LEA RDX,[name] / LEA R8,[paramdesc] / LEA R9,[handler]
//                        / CALL 0x14059E0D0
//   C  variable decl.    MOV R8D,type / LEA RDX,[name] / CALL 0x1405CA7B0
//
// A descriptor with no handler and no type is emitted as kind=descriptor rather
// than guessed. A name registered several times with different type ids is an
// overload set: each row keeps its own type and the merge step groups them.
//
// Usage, after the program has been analysed once:
//
//   analyzeHeadless <proj_dir> DBH \
//       -process DetroitBecomeHuman.exe -noanalysis \
//       -scriptPath tools/ghidra \
//       -postScript ExportMethodTables.java <out_dir>
//
// Run with -import on the first pass instead of -process. Addresses are the
// Ghidra image-base addresses, which match the RVAs recorded in the docs because
// the retail PE loads at 0x140000000.
//
//@category DetroitSDK

import java.io.File;
import java.io.PrintWriter;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionManager;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.listing.InstructionIterator;
import ghidra.program.model.listing.Listing;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.scalar.Scalar;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.ReferenceIterator;
import ghidra.program.model.symbol.ReferenceManager;

public class ExportMethodTables extends GhidraScript {

	private static final long A_CLASS_REG = 0x140558350L;
	private static final long B_FW_REG = 0x14059E0D0L;
	private static final long C_VAR_DECL = 0x1405CA7B0L;
	private static final long DESC_CREATE = 0x140565F50L;
	private static final long TYPE_CHECK = 0x1405665B0L;
	private static final long GETTER = 0x140566090L;
	private static final long SETTER = 0x140565FE0L;
	private static final long[] INITIALIZERS = { 0x140588FB0L, 0x140557E60L, 0x140588E20L };

	private static final int NAME_WINDOW = 8;
	private static final int DESCRIPTOR_WINDOW = 80;
	private static final int FRAMEWORK_WINDOW = 26;
	private static final int VARIABLE_WINDOW = 16;
	private static final int FACTORY_WINDOW = 200;

	private Memory memory;
	private Listing listing;
	private FunctionManager functions;
	private ReferenceManager references;

	private static class Row {
		long function;
		String api;
		long nameAddr;
		String name = "?";
		String kind;
		Long handler;
		final List<Long> types = new ArrayList<Long>();
		final List<Long> aux = new ArrayList<Long>();
		long callAddr;
	}

	private static class FunctionRow {
		long function;
		String name;
		int descriptors;
		int methods;
		int properties;
		int other;
	}

	private static class ClassRow {
		long factory;
		String factoryName;
		String className;
		Long classId;
		Long initCall;
		Long registrar;
	}

	/** Entries of every function that calls one of the three registration APIs. */
	private Map<Long, Function> registrars;

	@Override
	public void run() throws Exception {
		String[] args = getScriptArgs();
		String outDir = args.length > 0 ? args[0] : "out";
		File dir = new File(outDir);
		if (!dir.exists() && !dir.mkdirs()) {
			println("cannot create " + outDir);
			return;
		}

		memory = currentProgram.getMemory();
		listing = currentProgram.getListing();
		functions = currentProgram.getFunctionManager();
		references = currentProgram.getReferenceManager();

		Map<Long, Function> registrars = new LinkedHashMap<Long, Function>();
		registrars.putAll(functionsReferencing(A_CLASS_REG));
		registrars.putAll(functionsReferencing(B_FW_REG));
		registrars.putAll(functionsReferencing(C_VAR_DECL));
		this.registrars = registrars;
		println("registration functions: " + registrars.size());

		List<Row> entries = new ArrayList<Row>();
		List<FunctionRow> functionRows = new ArrayList<FunctionRow>();
		List<Long> ordered = new ArrayList<Long>(registrars.keySet());
		java.util.Collections.sort(ordered);

		int count = 0;
		for (Long entry : ordered) {
			Function function = registrars.get(entry);
			if ((count++ % 25) == 0) {
				println("  scanning " + count + "/" + ordered.size());
			}
			List<Row> rows = new ArrayList<Row>();
			try {
				rows.addAll(scanClassRegistrar(function));
				rows.addAll(scanFrameworkRegistrar(function));
				rows.addAll(scanVariableDecl(function));
			}
			catch (Exception exc) {
				println("  !! " + function.getName() + ": " + exc);
			}

			FunctionRow summary = new FunctionRow();
			summary.function = entry;
			summary.name = function.getName();
			summary.descriptors = rows.size();
			for (Row row : rows) {
				String name = readCString(row.nameAddr);
				if (name != null) {
					row.name = name;
				}
				row.function = entry;
				entries.add(row);
				if ("method".equals(row.kind)) {
					summary.methods++;
				}
				else if ("property".equals(row.kind) || "variable".equals(row.kind)) {
					summary.properties++;
				}
				else {
					summary.other++;
				}
			}
			functionRows.add(summary);
		}

		writeEntries(new File(dir, "ghidra_entries.tsv"), entries);
		writeFunctions(new File(dir, "ghidra_functions.tsv"), functionRows);

		Map<Long, Function> factories = new LinkedHashMap<Long, Function>();
		List<long[]> callerRows = new ArrayList<long[]>();
		List<String> callerNames = new ArrayList<String>();
		List<Long> seen = new ArrayList<Long>();
		for (Long entry : ordered) {
			ReferenceIterator it = references.getReferencesTo(at(entry));
			while (it.hasNext()) {
				Reference ref = it.next();
				Function caller = functions.getFunctionContaining(ref.getFromAddress());
				if (caller == null) {
					continue;
				}
				long key = caller.getEntryPoint().getOffset();
				if (key == entry) {
					continue;
				}
				long pair = (entry * 1000003L) ^ key;
				if (seen.contains(pair)) {
					continue;
				}
				seen.add(pair);
				callerRows.add(new long[] { entry, key });
				callerNames.add(caller.getName());
				if (!factories.containsKey(key)) {
					factories.put(key, caller);
				}
			}
		}
		writeCallers(new File(dir, "ghidra_callers.tsv"), callerRows, callerNames);

		List<ClassRow> classRows = new ArrayList<ClassRow>();
		// Class rows come from two sources: the factories that reference a
		// registrar, and every function that calls a class initializer. The
		// second set is the class registry itself, including classes that
		// register no methods of their own (all methods inherited).
		Map<Long, Function> classFunctions = new LinkedHashMap<Long, Function>();
		classFunctions.putAll(factories);
		for (long init : INITIALIZERS) {
			Map<Long, Function> named = functionsReferencing(init);
			for (Long key : named.keySet()) {
				if (!classFunctions.containsKey(key)) {
					classFunctions.put(key, named.get(key));
				}
			}
		}
		List<Long> factoryKeys = new ArrayList<Long>(classFunctions.keySet());
		java.util.Collections.sort(factoryKeys);
		for (Long key : factoryKeys) {
			Function factory = classFunctions.get(key);
			ClassRow row = new ClassRow();
			row.factory = key;
			row.factoryName = factory.getName();
			long[] found = classOfFactory(factory);
			if (found != null) {
				if (found[0] >= 0) {
					row.className = readCString(found[0]);
				}
				if (found[1] >= 0) {
					row.classId = Long.valueOf(found[1]);
				}
				if (found[2] >= 0) {
					row.initCall = Long.valueOf(found[2]);
				}
				if (found.length > 3 && found[3] >= 0) {
					row.registrar = Long.valueOf(found[3]);
				}
			}
			classRows.add(row);
		}
		writeClasses(new File(dir, "ghidra_classes.tsv"), classRows);

		println("entries: " + entries.size() + " over " + functionRows.size() + " functions");
		println("wrote " + new File(dir, "ghidra_entries.tsv").getAbsolutePath());
	}

	private Address at(long value) {
		return currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(value);
	}

	private String readCString(long value) {
		Address address = at(value);
		StringBuilder out = new StringBuilder();
		for (int i = 0; i < 96; i++) {
			int b;
			try {
				b = memory.getByte(address.add(i)) & 0xFF;
			}
			catch (Exception exc) {
				break;
			}
			if (b == 0) {
				break;
			}
			if (b < 32 || b > 126) {
				return null;
			}
			out.append((char) b);
		}
		return out.length() < 2 ? null : out.toString();
	}

	private Long absOperand(Instruction ins, int index) {
		if (index >= ins.getNumOperands()) {
			return null;
		}
		Object[] objects = ins.getOpObjects(index);
		if (objects == null || objects.length != 1) {
			return null;
		}
		Object object = objects[0];
		if (object instanceof Address) {
			return Long.valueOf(((Address) object).getOffset());
		}
		if (object instanceof Scalar) {
			return Long.valueOf(((Scalar) object).getUnsignedValue());
		}
		return null;
	}

	private String operandText(Instruction ins, int index) {
		if (index >= ins.getNumOperands()) {
			return "";
		}
		return ins.getDefaultOperandRepresentation(index).trim().toUpperCase();
	}

	private Long callTarget(Instruction ins) {
		if (ins == null || !ins.getFlowType().isCall()) {
			return null;
		}
		Long direct = absOperand(ins, 0);
		if (direct != null) {
			return direct;
		}
		Address[] flows = ins.getFlows();
		if (flows != null && flows.length == 1) {
			return Long.valueOf(flows[0].getOffset());
		}
		return null;
	}

	private List<Instruction> instructions(Function function) {
		List<Instruction> out = new ArrayList<Instruction>();
		InstructionIterator it = listing.getInstructions(function.getBody(), true);
		while (it.hasNext()) {
			out.add(it.next());
		}
		return out;
	}

	private Map<Long, Function> functionsReferencing(long target) {
		Map<Long, Function> found = new LinkedHashMap<Long, Function>();
		ReferenceIterator it = references.getReferencesTo(at(target));
		while (it.hasNext()) {
			Reference ref = it.next();
			Function function = functions.getFunctionContaining(ref.getFromAddress());
			if (function != null) {
				found.put(Long.valueOf(function.getEntryPoint().getOffset()), function);
			}
		}
		return found;
	}

	/**
	 * Nearest preceding string load whose value ends up in {@code register}. Handles
	 * both {@code LEA RDX,[str]} and the two-step {@code LEA RSI,[str] / MOV RDX,RSI}
	 * the compiler emits when the same pointer is reused.
	 */
	private Long stringBefore(List<Instruction> ins, int index, String register, int window,
			boolean stopAtDescriptor) {
		java.util.Set<String> sources = new java.util.HashSet<String>();
		sources.add(register);
		int k = index - 1;
		int steps = 0;
		while (k >= 0 && steps < window) {
			Instruction cur = ins.get(k);
			if (stopAtDescriptor) {
				Long target = callTarget(cur);
				if (target != null && target.longValue() == DESC_CREATE) {
					break;
				}
			}
			String mnemonic = cur.getMnemonicString().toUpperCase();
			if ("LEA".equals(mnemonic)) {
				String dest = operandText(cur, 0);
				Long value = absOperand(cur, 1);
				if (value != null && sources.contains(dest) &&
					readCString(value.longValue()) != null) {
					return value;
				}
			}
			else if ("MOV".equals(mnemonic) && sources.contains(operandText(cur, 0))) {
				String source = operandText(cur, 1);
				if (source.length() > 0 && source.matches("[RE][A-Z0-9]+")) {
					sources.add(source);
				}
			}
			k--;
			steps++;
		}
		return null;
	}

	private Long nameBefore(List<Instruction> ins, int index, String register, int window) {
		return stringBefore(ins, index, register, window, true);
	}

	private List<Row> scanClassRegistrar(Function function) {
		List<Instruction> ins = instructions(function);
		List<Row> rows = new ArrayList<Row>();
		int total = ins.size();
		for (int index = 0; index < total; index++) {
			Long target = callTarget(ins.get(index));
			if (target == null || target.longValue() != DESC_CREATE) {
				continue;
			}
			Long nameAddr = nameBefore(ins, index, "RCX", NAME_WINDOW);
			if (nameAddr == null) {
				continue;
			}

			Long handler = null;
			List<Long> typeCandidates = new ArrayList<Long>();
			List<Integer> typePositions = new ArrayList<Integer>();
			List<Long> aux = new ArrayList<Long>();
			long terminator = 0;
			int k = index + 1;
			int steps = 0;
			while (k < total && steps < DESCRIPTOR_WINDOW) {
				Instruction cur = ins.get(k);
				Long call = callTarget(cur);
				if (call != null) {
					long target2 = call.longValue();
					// A registration ends at the class registrar (a method) or at
					// the next descriptor. Setter/getter calls are recorded but do
					// not end the window: a method registration validates its
					// argument types through the same generated accessors before
					// it registers its handler.
					if (target2 == DESC_CREATE || target2 == A_CLASS_REG) {
						terminator = target2;
						break;
					}
					if (target2 == TYPE_CHECK || target2 == SETTER || target2 == GETTER) {
						if (!aux.contains(call)) {
							aux.add(call);
						}
					}
				}
				String mnemonic = cur.getMnemonicString().toUpperCase();
				if ("LEA".equals(mnemonic) && "R9".equals(operandText(cur, 0))) {
					Long value = absOperand(cur, 1);
					if (value != null && handler == null) {
						handler = value;
					}
				}
				else if ("MOV".equals(mnemonic) && "ECX".equals(operandText(cur, 0))) {
					Long value = absOperand(cur, 1);
					if (value != null) {
						typeCandidates.add(value);
						typePositions.add(Integer.valueOf(k));
					}
				}
				k++;
				steps++;
			}

			List<Long> types = new ArrayList<Long>();
			for (int i = 0; i < typeCandidates.size(); i++) {
				int position = typePositions.get(i).intValue();
				for (int follow = position + 1; follow < Math.min(position + 3, total); follow++) {
					Long call = callTarget(ins.get(follow));
					if (call != null && call.longValue() == TYPE_CHECK) {
						Long value = typeCandidates.get(i);
						if (!types.contains(value)) {
							types.add(value);
						}
						break;
					}
				}
			}

			Row row = new Row();
			row.api = "A";
			row.nameAddr = nameAddr.longValue();
			row.callAddr = ins.get(index).getAddress().getOffset();
			// `types` are the value types the registration validates its argument
			// against (CHARACTER 0x0FA6, bool 0x000B, float 0x000E, string 0x0010,
			// ...). A handler RVA means a method; a typed descriptor with no
			// handler is a property accessor registered by type.
			row.types.addAll(types);
			if (handler != null) {
				row.kind = "method";
				row.handler = handler;
			}
			else if (terminator == A_CLASS_REG) {
				// Registered through the class registrar without a resolvable
				// handler (the LEA R9 sits outside the window). Still a method.
				row.kind = "method";
			}
			else if (!types.isEmpty()) {
				row.kind = "property";
			}
			else {
				row.kind = "descriptor";
			}
			row.aux.addAll(aux);
			rows.add(row);
		}
		return rows;
	}

	private List<Row> scanFrameworkRegistrar(Function function) {
		List<Instruction> ins = instructions(function);
		List<Row> rows = new ArrayList<Row>();
		for (int index = 0; index < ins.size(); index++) {
			Long target = callTarget(ins.get(index));
			if (target == null || target.longValue() != B_FW_REG) {
				continue;
			}
			Long nameAddr = null;
			Long handler = null;
			Long param = null;
			int k = index - 1;
			int steps = 0;
			while (k >= 0 && steps < FRAMEWORK_WINDOW) {
				Instruction cur = ins.get(k);
				if ("LEA".equals(cur.getMnemonicString().toUpperCase())) {
					Long value = absOperand(cur, 1);
					if (value != null) {
						String where = operandText(cur, 0);
						if ("RDX".equals(where) && nameAddr == null) {
							nameAddr = value;
						}
						else if ("R9".equals(where) && handler == null) {
							handler = value;
						}
						else if ("R8".equals(where) && param == null) {
							param = value;
						}
					}
				}
				Long call = callTarget(cur);
				if (call != null && call.longValue() == B_FW_REG) {
					break;
				}
				k--;
				steps++;
			}
			if (nameAddr == null) {
				continue;
			}
			Row row = new Row();
			row.api = "B";
			row.nameAddr = nameAddr.longValue();
			row.kind = handler != null ? "method" : "property";
			row.handler = handler;
			if (param != null) {
				row.aux.add(param);
			}
			row.callAddr = ins.get(index).getAddress().getOffset();
			rows.add(row);
		}
		return rows;
	}

	private List<Row> scanVariableDecl(Function function) {
		List<Instruction> ins = instructions(function);
		List<Row> rows = new ArrayList<Row>();
		for (int index = 0; index < ins.size(); index++) {
			Long target = callTarget(ins.get(index));
			if (target == null || target.longValue() != C_VAR_DECL) {
				continue;
			}
			Long nameAddr = null;
			Long valueType = null;
			int k = index - 1;
			int steps = 0;
			while (k >= 0 && steps < VARIABLE_WINDOW) {
				Instruction cur = ins.get(k);
				String mnemonic = cur.getMnemonicString().toUpperCase();
				if ("LEA".equals(mnemonic) && "RDX".equals(operandText(cur, 0))) {
					Long value = absOperand(cur, 1);
					if (value != null && nameAddr == null) {
						nameAddr = value;
					}
				}
				else if ("MOV".equals(mnemonic) && "R8D".equals(operandText(cur, 0))) {
					Long value = absOperand(cur, 1);
					if (value != null && valueType == null) {
						valueType = value;
					}
				}
				Long call = callTarget(cur);
				if (call != null && call.longValue() == C_VAR_DECL) {
					break;
				}
				k--;
				steps++;
			}
			if (nameAddr == null) {
				continue;
			}
			Row row = new Row();
			row.api = "C";
			row.nameAddr = nameAddr.longValue();
			row.kind = "variable";
			if (valueType != null) {
				row.types.add(valueType);
			}
			row.callAddr = ins.get(index).getAddress().getOffset();
			rows.add(row);
		}
		return rows;
	}

	private long[] classOfFactory(Function function) {
		List<Instruction> ins = instructions(function);
		for (int index = 0; index < ins.size(); index++) {
			Long target = callTarget(ins.get(index));
			if (target == null) {
				continue;
			}
			boolean isInit = false;
			for (long candidate : INITIALIZERS) {
				if (target.longValue() == candidate) {
					isInit = true;
					break;
				}
			}
			if (!isInit) {
				continue;
			}

			long nameAddr = -1;
			long classId = -1;
			Long string = stringBefore(ins, index, "RDX", FACTORY_WINDOW, false);
			if (string != null) {
				nameAddr = string.longValue();
			}
			int k = index - 1;
			int steps = 0;
			while (k >= 0 && steps < FACTORY_WINDOW) {
				Instruction cur = ins.get(k);
				if ("MOV".equals(cur.getMnemonicString().toUpperCase()) &&
					"R8D".equals(operandText(cur, 0))) {
					Long value = absOperand(cur, 1);
					if (value != null) {
						classId = value.longValue();
						break;
					}
				}
				k--;
				steps++;
			}
			if (nameAddr < 0) {
				// A few classes register their name through a pointer slot.
				k = index - 1;
				steps = 0;
				while (k >= 0 && steps < FACTORY_WINDOW) {
					Instruction cur = ins.get(k);
					if ("MOV".equals(cur.getMnemonicString().toUpperCase()) &&
						"RDX".equals(operandText(cur, 0))) {
						Long slot = absOperand(cur, 1);
						if (slot != null) {
							Long indirect = readPointerString(slot.longValue());
							if (indirect != null) {
								nameAddr = indirect.longValue();
								break;
							}
						}
					}
					k--;
					steps++;
				}
			}
			return new long[] { nameAddr, classId, ins.get(index).getAddress().getOffset(),
				registrarBefore(ins, index) };
		}
		return null;
	}

	/**
	 * The registrar a class initializer is handed as its sixth argument.
	 *
	 * The initializer takes the class registrar as a stack argument, so the call
	 * is preceded by `LEA RAX,[registrar]` / `MOV [RSP+0x28],RAX` (or at a
	 * different slot, depending on the frame). Requiring the address to be a
	 * known registrar separates it from the other code pointers the same
	 * prologue stores (destructors, comparators).
	 */
	private long registrarBefore(List<Instruction> ins, int index) {
		int k = index - 1;
		int steps = 0;
		while (k >= 0 && steps < FACTORY_WINDOW) {
			Instruction cur = ins.get(k);
			if ("LEA".equals(cur.getMnemonicString().toUpperCase())) {
				Long value = absOperand(cur, 1);
				if (value != null && registrars.containsKey(value)) {
					String source = operandText(cur, 0);
					for (int j = k + 1; j < Math.min(k + 4, ins.size()); j++) {
						Instruction store = ins.get(j);
						if (!"MOV".equals(store.getMnemonicString().toUpperCase())) {
							continue;
						}
						String destination = operandText(store, 0);
						if (destination.indexOf("[RSP") >= 0 &&
							operandText(store, 1).endsWith(source)) {
							return value.longValue();
						}
					}
				}
			}
			k--;
			steps++;
		}
		return -1;
	}

	/** Address of the string a pointer slot holds, or null when it is not a string. */
	private Long readPointerString(long slot) {
		try {
			long value = memory.getLong(at(slot));
			if (readCString(value) != null) {
				return Long.valueOf(value);
			}
		}
		catch (Exception exc) {
			return null;
		}
		return null;
	}

	private void writeEntries(File file, List<Row> rows) throws Exception {
		PrintWriter writer = new PrintWriter(file, "UTF-8");
		try {
			writer.print("function\tapi\tname\tkind\thandler\ttypes\taux\tcall_addr\n");
			for (Row row : rows) {
				writer.print(String.format("0x%x\t%s\t%s\t%s\t%s\t%s\t%s\t0x%x%n",
					Long.valueOf(row.function), row.api, row.name.replace('\t', ' '), row.kind,
					row.handler == null ? "" : String.format("0x%x", row.handler),
					join(row.types), join(row.aux), Long.valueOf(row.callAddr)));
			}
		}
		finally {
			writer.close();
		}
	}

	private void writeFunctions(File file, List<FunctionRow> rows) throws Exception {
		PrintWriter writer = new PrintWriter(file, "UTF-8");
		try {
			writer.print("function\tname\tdescriptors\tmethods\tproperties\tother\n");
			for (FunctionRow row : rows) {
				writer.print(String.format("0x%x\t%s\t%d\t%d\t%d\t%d%n",
					Long.valueOf(row.function), row.name, Integer.valueOf(row.descriptors),
					Integer.valueOf(row.methods), Integer.valueOf(row.properties),
					Integer.valueOf(row.other)));
			}
		}
		finally {
			writer.close();
		}
	}

	private void writeCallers(File file, List<long[]> rows, List<String> names) throws Exception {
		PrintWriter writer = new PrintWriter(file, "UTF-8");
		try {
			writer.print("function\tcaller\tcaller_name\n");
			for (int i = 0; i < rows.size(); i++) {
				writer.print(String.format("0x%x\t0x%x\t%s%n",
					Long.valueOf(rows.get(i)[0]), Long.valueOf(rows.get(i)[1]), names.get(i)));
			}
		}
		finally {
			writer.close();
		}
	}

	private void writeClasses(File file, List<ClassRow> rows) throws Exception {
		PrintWriter writer = new PrintWriter(file, "UTF-8");
		try {
			writer.print("factory\tfactory_name\tclass_name\tclass_id\tinit_call\tregistrar\n");
			for (ClassRow row : rows) {
				writer.print(String.format("0x%x\t%s\t%s\t%s\t%s\t%s%n",
					Long.valueOf(row.factory), row.factoryName,
					row.className == null ? "" : row.className.replace('\t', ' '),
					row.classId == null ? "" : String.format("0x%x", row.classId),
					row.initCall == null ? "" : String.format("0x%x", row.initCall),
					row.registrar == null ? "" : String.format("0x%x", row.registrar)));
			}
		}
		finally {
			writer.close();
		}
	}

	private String join(List<Long> values) {
		StringBuilder out = new StringBuilder();
		for (Long value : values) {
			if (out.length() > 0) {
				out.append(';');
			}
			out.append(String.format("0x%x", value));
		}
		return out.toString();
	}
}

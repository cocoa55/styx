import Lean
import Styx.Audit
import Styx.Range

open Lean Meta

namespace StyxCodegen

inductive Shape where
  | enum (ctors : Array Name)
  | struct (ctor : Name) (fields : Array (String × Expr))
  | variant (ctors : Array (Name × Array (String × Expr)))

structure UserType where
  name : Name
  shape : Shape

structure State where
  order : Array UserType := #[]
  done : NameSet := {}
  active : NameSet := {}
  cppNames : Std.HashMap String Name := {}
  ns : String := ""

abbrev M := StateT State MetaM

def cppKeywords : List String :=
  ["alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case",
   "catch", "char", "char8_t", "char16_t", "char32_t", "class", "compl", "concept", "const",
   "consteval", "constexpr", "constinit", "const_cast", "continue", "co_await", "co_return",
   "co_yield", "decltype", "default", "delete", "do", "double", "dynamic_cast", "else", "enum",
   "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int",
   "long", "mutable", "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or",
   "or_eq", "private", "protected", "public", "register", "reinterpret_cast", "requires", "return",
   "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct", "switch",
   "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename",
   "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq"]

def ident (s : String) : MetaM String := do
  let ok := !s.isEmpty && (s.front.isAlpha || s.front == '_') &&
    s.all (fun c => c.isAlphanum || c == '_') && s.all (fun c : Char => c.toNat < 128)
  unless ok do throwError "styx-codegen: `{s}` is not a valid C++ identifier"
  return if cppKeywords.contains s then s ++ "_" else s

def lastName (n : Name) : MetaM String := do
  match n with
  | .str _ s => ident s
  | _ => throwError "styx-codegen: unsupported name `{n}`"

def capitalize (s : String) : String :=
  match s.toList with
  | c :: cs => String.ofList (c.toUpper :: cs)
  | [] => s

def snake (s : String) : String := Id.run do
  let mut out := ""
  let mut first := true
  for c in s.toList do
    if c.isUpper then
      unless first do out := out.push '_'
      out := out.push c.toLower
    else
      out := out.push c
    first := false
  return out

def intWidth? : Name → Option (Bool × Nat)
  | ``UInt8 => some (false, 8)
  | ``UInt16 => some (false, 16)
  | ``UInt32 => some (false, 32)
  | ``UInt64 => some (false, 64)
  | ``Int8 => some (true, 8)
  | ``Int16 => some (true, 16)
  | ``Int32 => some (true, 32)
  | ``Int64 => some (true, 64)
  | _ => none

def isUnit (ty : Expr) : Bool :=
  ty.isConstOf ``Unit || ty.isAppOfArity ``PUnit 0 || ty.getAppFn.isConstOf ``PUnit

def unfoldAbbrevs (ty : Expr) : MetaM Expr := do
  Meta.transform (← instantiateMVars ty) (pre := fun e => do
    let e ← whnfR e
    return if e.isConstOf ``PUnit then .done (mkConst ``Unit) else .continue e)

def ctorFields (ctor : Name) : MetaM (Array (String × Expr)) := do
  let info ← getConstInfoCtor ctor
  forallTelescopeReducing info.type fun args _ => do
    let mut out := #[]
    for i in [info.numParams:args.size] do
      let arg := args[i]!
      let decl ← arg.fvarId!.getDecl
      let raw := decl.userName.eraseMacroScopes
      let nm ← match raw with
        | .str .anonymous s =>
          if s.all (fun c => c.isAlphanum || c == '_') && s.all (fun c : Char => c.toNat < 128) && !s.isEmpty
            then ident s else pure s!"f{i - info.numParams}"
        | _ => pure s!"f{i - info.numParams}"
      let ty ← unfoldAbbrevs decl.type
      if ty.hasFVar then throwError "styx-codegen: dependent field in `{ctor}` is not supported"
      out := out.push (nm, ty)
    return out

partial def zeroWidth (ty : Expr) : MetaM Bool := do
  let ty ← instantiateMVars ty
  if isUnit ty then return true
  let some n := ty.getAppFn.constName? | return false
  if n == ``String || n == ``ByteArray || n == ``Bool || (intWidth? n).isSome then return false
  unless ty.getAppArgs.isEmpty && isStructure (← getEnv) n do return false
  let some (.inductInfo ind) := (← getEnv).find? n | return false
  let [c] := ind.ctors | return false
  for (_, fty) in ← ctorFields c do
    unless ← zeroWidth fty do return false
  return true

mutual

partial def seqElem (ty : Expr) : M String := do
  if ← zeroWidth ty then
    throwError "styx-codegen: sequence element type `{ty}` encodes to zero bytes"
  cppType ty

partial def cppType (ty : Expr) : M String := do
  let ty ← instantiateMVars ty
  let fn := ty.getAppFn
  let args := ty.getAppArgs
  match fn.constName?, args.size with
  | some n, 0 =>
    if let some (signed, w) := intWidth? n then
      return s!"std::{if signed then "int" else "uint"}{w}_t"
    if n == ``Bool then return "bool"
    if n == ``Unit || n == ``PUnit then return "std::monostate"
    if n == ``String then return "std::string"
    if n == ``ByteArray then return "std::vector<std::uint8_t>"
    visitUser n
    return s!"{(← get).ns}::{← lastName n}"
  | some ``PUnit, _ => return "std::monostate"
  | some ``Option, 1 => return s!"std::optional<{← cppType args[0]!}>"
  | some ``List, 1 | some ``Array, 1 => return s!"std::vector<{← seqElem args[0]!}>"
  | some ``Except, 2 =>
    let e ← cppType args[0]!
    if isUnit args[1]! then return s!"std::expected<void, {e}>"
    return s!"std::expected<{← cppType args[1]!}, {e}>"
  | _, _ => throwError "styx-codegen: type `{ty}` has no C++ mapping"

partial def visitUser (n : Name) : M Unit := do
  let st ← get
  if st.done.contains n then return
  if st.active.contains n then throwError "styx-codegen: `{n}` is recursive"
  let env ← getEnv
  let some (.inductInfo ind) := env.find? n
    | throwError "styx-codegen: `{n}` is not an inductive type"
  unless ind.numParams == 0 && ind.numIndices == 0 && !ind.isRec do
    throwError "styx-codegen: `{n}` must be a non-recursive type without parameters"
  let cpp ← lastName n
  if let some other := st.cppNames.get? cpp then
    throwError "styx-codegen: `{n}` and `{other}` both map to C++ name `{cpp}`"
  modify fun st => { st with active := st.active.insert n, cppNames := st.cppNames.insert cpp n }
  let ctors ← ind.ctors.toArray.mapM fun c => do return (c, ← ctorFields c)
  for (_, fs) in ctors do
    for (_, fty) in fs do
      discard <| cppType fty
  let shape :=
    if isStructure env n then Shape.struct ctors[0]!.1 ctors[0]!.2
    else if ctors.all (·.2.isEmpty) then Shape.enum (ctors.map (·.1))
    else Shape.variant ctors
  modify fun st => { st with
    active := st.active.erase n, done := st.done.insert n,
    order := st.order.push { name := n, shape } }

end

def intLiteral (signed : Bool) (w : Nat) (v : Int) : String :=
  let ty := s!"std::{if signed then "int" else "uint"}{w}_t"
  if signed && (v == -(2 ^ (w - 1)) || v == 2 ^ (w - 1) - 1) then
    s!"std::numeric_limits<{ty}>::{if v < 0 then "min" else "max"}()"
  else if w == 64 then
    s!"{ty}\{{v}{if signed then "LL" else "ULL"}}"
  else s!"{ty}\{{v}}"

def intExpr (signed : Bool) (w : Nat) (v : Int) : Expr :=
  let tyName := Name.mkSimple s!"{if signed then "Int" else "UInt"}{w}"
  if signed then mkApp (mkConst (tyName ++ `ofInt)) (toExpr v)
  else mkApp (mkConst (tyName ++ `ofNat)) (mkNatLit v.toNat)

def fieldRanges (n : Name) : MetaM (Array (Option (Int × Int))) := do
  let env ← getEnv
  unless isStructure env n do return #[]
  return (getStructureFields env n).map fun f => Styx.Range.get? env (n ++ f)

def ctorRanges (c : Name) : MetaM (Array (Option (Int × Int))) := do
  let env ← getEnv
  let some (.ctorInfo info) := env.find? c | return #[]
  forallTelescopeReducing info.type fun xs _ => do
    let mut out := #[]
    for x in xs[info.numParams:] do
      out := out.push (Styx.Range.get? env (c ++ (← x.fvarId!.getDecl).userName))
    return out

def fieldFavored (n : Name) : MetaM (Array (Option (List Int))) := do
  let env ← getEnv
  unless isStructure env n do return #[]
  return (getStructureFields env n).map fun f => Styx.Range.favored? env (n ++ f)

def ctorFavored (c : Name) : MetaM (Array (Option (List Int))) := do
  let env ← getEnv
  let some (.ctorInfo info) := env.find? c | return #[]
  forallTelescopeReducing info.type fun xs _ => do
    let mut out := #[]
    for x in xs[info.numParams:] do
      out := out.push (Styx.Range.favored? env (c ++ (← x.fvarId!.getDecl).userName))
    return out

def weights? (ctors : Array Name) : MetaM (Option String) := do
  let env ← getEnv
  let ws := ctors.map (Styx.Range.weight? env)
  unless ws.any (·.isSome) do return none
  return some (", ".intercalate (ws.map fun w => s!"{w.getD 1}U").toList)

def intLiteralOf (ty : Expr) (v : Int) : Option String := do
  let (signed, w) ← intWidth? (← ty.constName?)
  return intLiteral signed w v

def ctorStructName (ty ctor : Name) : MetaM String := do
  return (← lastName ty) ++ capitalize (← lastName ctor)

def emitFields (fields : Array (String × Expr)) : M String := do
  let mut out := ""
  for (f, ty) in fields do
    out := out ++ s!"  {← cppType ty} {f}\{};\n"
  return out

def emitStruct (name : String) (fields : Array (String × Expr)) : M String := do
  return s!"struct {name} \{\n{← emitFields fields}  friend bool operator==(const {name}&, const {name}&) = default;\n};\n\n"

def emitType (t : UserType) : M String := do
  let name ← lastName t.name
  match t.shape with
  | .enum ctors =>
    let mut members := #[]
    for i in [0:ctors.size] do
      members := members.push s!"  {← lastName ctors[i]!} = {i},"
    return s!"enum class {name} : std::uint8_t \{\n{"\n".intercalate members.toList}\n};\n\n"
  | .struct _ fields => emitStruct name fields
  | .variant ctors =>
    let mut out := ""
    let mut alts := #[]
    for (c, fs) in ctors do
      let cs ← ctorStructName t.name c
      out := out ++ (← emitStruct cs fs)
      alts := alts.push cs
    return out ++ s!"using {name} = std::variant<{", ".intercalate alts.toList}>;\n\n"

def warnRenamed (t : UserType) : M Unit := do
  let note := fun (kind raw cpp : String) =>
    IO.eprintln s!"styx-codegen: {kind} `{raw}` of `{t.name}` is `{cpp}` in C++, because `{raw}` is a C++ keyword"
  let ctor := fun (c : Name) (cpp : MetaM String) => do
    let raw := c.componentsRev.head!.toString (escape := false)
    if cppKeywords.contains raw then note "constructor" raw (← cpp)
  let fields := fun (fs : Array (String × Expr)) => do
    for (f, _) in fs do
      let raw := (f.dropEnd 1).toString
      if f.endsWith "_" && cppKeywords.contains raw then note "field" raw f
  match t.shape with
  | .enum ctors => for c in ctors do ctor c (lastName c)
  | .struct _ fs => fields fs
  | .variant ctors =>
    for (c, fs) in ctors do
      ctor c (ctorStructName t.name c)
      fields fs

def emitSimpler (ns q : String) (t : UserType) (ctors : Array (Name × Array (String × Expr))) : M String := do
  let mut body := ""
  for i in [1:ctors.size] do
    let from_ := ctors[i]!.2
    let mut rows := ""
    for j in [0:i] do
      let (c, fields) := ctors[j]!
      let turns := if fields.isEmpty then 1 else max 1 (from_.filter fun f => fields.any (·.2 == f.2)).size
      let mut seen : Array String := #[]
      for turn in [0:turns] do
        let mut vals := #[]
        let mut used : Array Expr := #[]
        for (_, ty) in fields do
          let same := from_.filter (·.2 == ty)
          let at_ := (used.filter (· == ty)).size
          used := used.push ty
          vals := vals.push <| if same.isEmpty then "{}" else s!"v->{same[(at_ + turn) % same.size]!.1}"
        let row := s!"      out.emplace_back({ns}::{← ctorStructName t.name c}\{{", ".intercalate vals.toList}});\n"
        unless seen.contains row do
          seen := seen.push row
          rows := rows ++ row
    let used := (rows.splitOn "v->").length > 1
    let test := if used then s!"const auto* v = std::get_if<{i}>(&value)" else s!"value.index() == {i}U"
    body := body ++ s!"    if ({test}) \{\n{rows}    }\n"
  return s!"template <>\nstruct Simpler<{q}> \{\n  static std::vector<{q}> of(const {q}& value) \{\n    std::vector<{q}> out;\n{body}    return out;\n  }\n};\n\n"

def emitCodec (ns : String) (t : UserType) (isOp : Bool) : M String := do
  let name ← lastName t.name
  let q := s!"{ns}::{name}"
  let structCodec (qn label : String) (fields : Array (String × Expr)) (ranges : Array (Option (Int × Int)))
      (favored : Array (Option (List Int))) : M String := do
    let mut enc := ""
    let mut dec := ""
    let mut vals := #[]
    let mut arbs := #[]
    let mut oks := #[]
    let mut cands := ""
    for i in [0:fields.size] do
      let (f, ty) := fields[i]!
      let cty ← cppType ty
      let cq := cty
      enc := enc ++ s!"    Codec<{cq}>::encode(out, value.{f});\n"
      dec := dec ++ s!"    auto {f}_ = Codec<{cq}>::decode(in);\n    if (!{f}_) return std::nullopt;\n"
      vals := vals.push s!"*{f}_"
      oks := oks.push s!"Ranges<{cq}>::ok(value.{f})"
      cands := cands ++ s!"    for (auto&& c : Candidates<{cq}>::of(value.{f})) \{\n      {qn} v = value;\n      v.{f} = c;\n      out.push_back(v);\n    }\n"
      match ranges[i]?.join, ranges[i]?.join.bind fun (lo, hi) => do return (← intLiteralOf ty lo, ← intLiteralOf ty hi) with
      | some _, some (lo, hi) =>
        arbs := arbs.push s!"arbitrary_in<{cq}>(rng, {lo}, {hi})"
        let (tmin, tmax) := (ty.constName?.bind Styx.Range.intBounds?).getD (0, 0)
        let (rlo, rhi) := ranges[i]!.getD (0, 0)
        if rlo != tmin then oks := oks.push s!"value.{f} >= {lo}"
        if rhi != tmax then oks := oks.push s!"value.{f} <= {hi}"
      | some (lo, hi), none =>
        if ty.getAppFn.constName?.any Styx.Range.seqNames.contains then
          arbs := arbs.push s!"arbitrary_sized<{cq}>(rng, {lo}U, {hi}U)"
          if lo != 0 then oks := oks.push s!"value.{f}.size() >= {lo}U"
          if hi != 2 ^ 32 - 1 then oks := oks.push s!"value.{f}.size() <= {hi}U"
        else arbs := arbs.push s!"Codec<{cq}>::arbitrary(rng)"
      | _, _ => arbs := arbs.push s!"Codec<{cq}>::arbitrary(rng)"
      if let some vs := favored[i]?.join then
        if let some (lo, hi) := ranges[i]?.join then
          for v in vs do
            unless lo ≤ v && v ≤ hi do
              throwError "styx-codegen: cpp_favor value {v} of field `{f}` is outside its cpp_range ({lo}, {hi})"
        let lits := vs.filterMap (intLiteralOf ty)
        arbs := arbs.set! i s!"arbitrary_favored(rng, std::array<{cq}, {lits.length}>\{{", ".intercalate lits}}, [&] \{ return {arbs[i]!}; })"
    let encBody := if fields.isEmpty then "    static_cast<void>(out);\n    static_cast<void>(value);\n" else enc
    let decBody := if fields.isEmpty then "    static_cast<void>(in);\n" else dec
    let arbBody := if fields.isEmpty then "    static_cast<void>(rng);\n" else ""
    let okBody := if oks.isEmpty then "    static_cast<void>(value);\n    return true;\n"
      else s!"    return {" && ".intercalate oks.toList};\n"
    let rangesSpec := s!"template <>\nstruct Ranges<{qn}> \{\n  static bool ok(const {qn}& value) \{\n{okBody}  }\n};\n\n"
    let candBody := if fields.isEmpty then "    static_cast<void>(value);\n    return {};\n"
      else s!"    std::vector<{qn}> out;\n{cands}    return out;\n"
    let candSpec := s!"template <>\nstruct Candidates<{qn}> \{\n  static std::vector<{qn}> of(const {qn}& value) \{\n{candBody}  }\n};\n\n"
    let labelSpec := s!"template <>\nstruct Label<{qn}> \{\n  static std::string of(const {qn}& value) \{\n    static_cast<void>(value);\n    return \"{label}\";\n  }\n};\n\n"
    let sketches := fields.map fun (f, _) => s!"\"{f} \" + Sketch<std::decay_t<decltype(value.{f})>>::of(value.{f})"
    let sketchBody := if fields.isEmpty then s!"    static_cast<void>(value);\n    return \"{label}\";\n"
      else s!"    return std::string(\"{label}\{\") + {" + \", \" + ".intercalate sketches.toList} + \"}\";\n"
    let sketchSpec := s!"template <>\nstruct Sketch<{qn}> \{\n  static std::string of(const {qn}& value) \{\n{sketchBody}  }\n};\n\n"
    let diffs := String.join (fields.toList.map fun (f, _) =>
      s!"    Diff<std::decay_t<decltype(spec.{f})>>::of(path + \".{f}\", spec.{f}, impl.{f}, out);\n")
    let diffBody := if fields.isEmpty then
      "    static_cast<void>(path);\n    static_cast<void>(spec);\n    static_cast<void>(impl);\n    static_cast<void>(out);\n" else diffs
    let diffSpec := s!"template <>\nstruct Diff<{qn}> \{\n  static void of(const std::string& path, const {qn}& spec, const {qn}& impl, std::vector<std::string>& out) \{\n{diffBody}  }\n};\n\n"
    return rangesSpec ++ candSpec ++ labelSpec ++ sketchSpec ++ diffSpec ++ s!"template <>\nstruct Codec<{qn}> \{\n  static void encode(std::vector<std::uint8_t>& out, const {qn}& value) \{\n{encBody}  }\n  static std::optional<{qn}> decode(ByteCursor& in) \{\n{decBody}    return {qn}\{{", ".intercalate vals.toList}};\n  }\n  template <class R>\n  static {qn} arbitrary(R& rng) \{\n{arbBody}    return {qn}\{{", ".intercalate arbs.toList}};\n  }\n};\n\n"
  match t.shape with
  | .enum ctors =>
    let pick := match ← weights? ctors with
      | some ws => s!"weighted_pick(rng, std::array<std::uint32_t, {ctors.size}>\{{ws}})"
      | none => s!"rng.next_u64() % {ctors.size}U"
    let names ← ctors.mapM fun c => lastName c
    let cases := String.join (names.toList.map fun c => s!"      case {q}::{c}: return \"{c}\";\n")
    let labelSpec := s!"template <>\nstruct Label<{q}> \{\n  static std::string of({q} value) \{\n    switch (value) \{\n{cases}    }\n    return \"?\";\n  }\n};\n\ntemplate <>\nstruct Sketch<{q}> \{\n  static std::string of({q} value) \{ return Label<{q}>::of(value); }\n};\n\n"
    return labelSpec ++ s!"template <>\nstruct Codec<{q}> \{\n  static void encode(std::vector<std::uint8_t>& out, {q} value) \{\n    out.push_back(static_cast<std::uint8_t>(value));\n  }\n  static std::optional<{q}> decode(ByteCursor& in) \{\n    const auto tag = in.read_u8();\n    if (!tag || *tag >= {ctors.size}U) return std::nullopt;\n    return static_cast<{q}>(*tag);\n  }\n  template <class R>\n  static {q} arbitrary(R& rng) \{\n    return static_cast<{q}>({pick});\n  }\n};\n\n"
  | .struct _ fields => structCodec q name fields (← fieldRanges t.name) (← fieldFavored t.name)
  | .variant ctors =>
    let mut out := ""
    for (c, fs) in ctors do
      out := out ++ (← structCodec s!"{ns}::{← ctorStructName t.name c}" (← lastName c) fs (← ctorRanges c) (← ctorFavored c))
    if !isOp && ctors.size > 1 then out := out ++ (← emitSimpler ns q t ctors)
    if let some ws ← weights? (ctors.map (·.1)) then
      out := out ++ s!"template <>\nstruct Weights<{q}> \{\n  static constexpr std::array<std::uint32_t, {ctors.size}> values\{{ws}};\n};\n\n"
    return out

def cppQualify (_ns : String) (cty : String) : String := cty

def maxSamples : Nat := 24

def stringSamples : List String := ["", "a", "héllo wörld", "\x00€𝄞\x7f"]

def byteSamples : List (List UInt8) := [[], [0], [0xff, 0x00, 0x7f, 0x80]]

def cppString (s : String) : String :=
  let bytes := s.toUTF8.toList
  let esc := String.join (bytes.map fun b =>
    let c := Char.ofNat b.toNat
    if c.isAlphanum || c == ' ' then c.toString
    else "\\" ++ String.ofList (Nat.toDigits 8 (b.toNat + 512) |>.drop 1))
  if bytes.isEmpty then "std::string{}" else s!"std::string(\"{esc}\", {bytes.length}U)"

def byteArrayExpr (bs : List UInt8) : MetaM Expr := do
  let lit ← mkListLit (mkConst ``UInt8) (bs.map fun b => mkApp (mkConst ``UInt8.ofNat) (mkNatLit b.toNat))
  return mkApp (mkConst ``ByteArray.mk) (mkApp2 (mkConst ``List.toArray [0]) (mkConst ``UInt8) lit)

def intSamples (signed : Bool) (w : Nat) : List Int :=
  if signed then [0, 1, -1, -(2 ^ (w - 1)), 2 ^ (w - 1) - 1]
  else ([0, 1, 2 ^ w - 1, (0x0102030405060708 : Nat) % 2 ^ w] : List Nat).eraseDups.map Int.ofNat

def lcgNext (s : Nat) : Nat := (s * 6364136223846793005 + 1442695040888963407) % 2 ^ 64

def lcgPick (s n : Nat) : Nat := (s / 2 ^ 33) % n

def zipSamples (fieldSamples : Array (Array (Expr × String))) : Array (Array (Expr × String)) := Id.run do
  let k := fieldSamples.foldl (fun m s => max m s.size) 1
  let mut out := #[]
  for i in [0:min k maxSamples] do
    out := out.push (fieldSamples.map fun s => s[i % s.size]!)
  let combos := fieldSamples.foldl (fun m s => m * s.size) 1
  if combos <= out.size then return out
  let mut seed := fieldSamples.size + k
  while out.size < maxSamples do
    let mut row := #[]
    for s in fieldSamples do
      seed := lcgNext seed
      row := row.push s[lcgPick seed s.size]!
    out := out.push row
  return out

def lengthSamples (lo hi : Int) : List Nat :=
  [lo, min hi (lo + 1), min hi (lo + 3)].eraseDups.map Int.toNat

def patternBytes (k : Nat) : List UInt8 :=
  (List.range k).map fun i => UInt8.ofNat ((i * 37 + k * 11 + 0x7f) % 256)

partial def samples (ns : String) (ty : Expr) (lens : Option (List Nat) := none) : M (Array (Expr × String)) := do
  let ty ← instantiateMVars ty
  let fn := ty.getAppFn
  let args := ty.getAppArgs
  let cty := cppQualify ns (← cppType ty)
  let rangedSamples (fields : Array (String × Expr)) (ranges : Array (Option (Int × Int))) :
      M (Array (Array (Expr × String))) := do
    let mut fss := #[]
    for i in [0:fields.size] do
      let fty := fields[i]!.2
      let isSeq := fty.getAppFn.constName?.any Styx.Range.seqNames.contains
      let all ← match ranges[i]?.join with
        | some (lo, hi) => if isSeq then samples ns fty (some (lengthSamples lo hi)) else samples ns fty
        | none => samples ns fty
      fss := fss.push <| match ranges[i]?.join, fty.constName?.bind intWidth? with
        | some (lo, hi), some (signed, w) =>
          ([lo, hi, min hi (lo + 1), (lo + hi) / 2].eraseDups.toArray.map fun v =>
            (intExpr signed w v, intLiteral signed w v))
        | _, _ => all
    return fss
  match fn.constName?, args.size with
  | some n, 0 =>
    if let some (signed, w) := intWidth? n then
      return (intSamples signed w).toArray.map fun v => (intExpr signed w v, intLiteral signed w v)
    if n == ``Bool then return #[(mkConst ``false, "false"), (mkConst ``true, "true")]
    if n == ``Unit then return #[(mkConst ``Unit.unit, "std::monostate{}")]
    if n == ``String then return stringSamples.toArray.map fun str => (mkStrLit str, cppString str)
    if n == ``ByteArray then
      let bss := match lens with
        | some ks => ks.map patternBytes
        | none => byteSamples
      return ← bss.toArray.mapM fun bs => do
        return (← byteArrayExpr bs, s!"{cty}\{{", ".intercalate (bs.map (s!"std::uint8_t\{{·.toNat}}"))}}")
    let st ← get
    let some t := st.order.find? (·.name == n) | throwError "styx-codegen: unknown type `{n}`"
    match t.shape with
    | .enum ctors => ctors.mapM fun c => do return (mkConst c, s!"{cty}::{← lastName c}")
    | .struct c fields =>
      let fss ← rangedSamples fields (← fieldRanges n)
      return (zipSamples fss).map fun vs =>
        (mkAppN (mkConst c) (vs.map (·.1)), s!"{cty}\{{", ".intercalate (vs.map (·.2)).toList}}")
    | .variant ctors =>
      let mut out := #[]
      for (c, fields) in ctors do
        let cs := s!"{ns}::{← ctorStructName n c}"
        let fss ← rangedSamples fields (← ctorRanges c)
        for vs in zipSamples fss do
          out := out.push (mkAppN (mkConst c) (vs.map (·.1)),
            s!"{cty}\{{cs}\{{", ".intercalate (vs.map (·.2)).toList}}}")
      return out
  | some ``Option, 1 =>
    let inner ← samples ns args[0]!
    let somes := inner.map fun (e, s) => (mkApp2 (mkConst ``Option.some [0]) args[0]! e, s!"{cty}\{{s}}")
    return (#[(mkApp (mkConst ``Option.none [0]) args[0]!, s!"{cty}\{std::nullopt}")] ++ somes).extract 0 maxSamples
  | some ``List, 1 | some ``Array, 1 =>
    let inner ← samples ns args[0]!
    let pick := fun (k : Nat) => (List.range k).map fun i => inner[(i * 7 + k) % inner.size]!
    let mut out := #[]
    for k in lens.getD [0, 1, 3] do
      let items := pick k
      let lit ← mkListLit args[0]! (items.map (·.1))
      let e := if fn.isConstOf ``Array then mkApp2 (mkConst ``List.toArray [0]) args[0]! lit else lit
      out := out.push (e, s!"{cty}\{{", ".intercalate (items.map (·.2))}}")
    return out
  | some ``Except, 2 =>
    let es ← samples ns args[0]!
    let oks ← samples ns args[1]!
    let okSamples := oks.map fun (e, s) =>
      (mkApp3 (mkConst ``Except.ok [0, 0]) args[0]! args[1]! e,
        if isUnit args[1]! then s!"{cty}\{}" else s!"{cty}\{{s}}")
    let errSamples := es.map fun (e, s) =>
      (mkApp3 (mkConst ``Except.error [0, 0]) args[0]! args[1]! e, s!"{cty}\{std::unexpect, {s}}")
    return (okSamples ++ errSamples).extract 0 maxSamples
  | _, _ => throwError "styx-codegen: no samples for `{ty}`"

def listU8Ty : Expr := mkApp (mkConst ``List [0]) (mkConst ``UInt8)

def chunks {α : Type} (xs : Array α) (n : Nat) : Array (Array α) := Id.run do
  let mut out := #[]
  let mut i := 0
  while i < xs.size do
    out := out.push (xs.extract i (i + n))
    i := i + n
  return out

unsafe def evalByteLists (es : Array Expr) : MetaM (Array (List UInt8)) := do
  let ty := mkApp (mkConst ``List [0]) listU8Ty
  let mut out := #[]
  for chunk in chunks es 32 do
    let lit ← mkListLit listU8Ty chunk.toList
    out := out ++ (← evalExpr (List (List UInt8)) ty lit).toArray
  return out

unsafe def evalReencode (ty : Expr) (inputs : Array (List UInt8)) : MetaM (Array (Option (List UInt8))) := do
  let optTy := mkApp (mkConst ``Option [0]) listU8Ty
  let mut out := #[]
  for chunk in chunks inputs 32 do
    let es ← chunk.mapM fun bs => mkAppOptM `Styx.WireCodec.reencode #[ty, none, toExpr bs]
    let lit ← mkListLit optTy es.toList
    out := out ++ (← evalExpr (List (Option (List UInt8))) (mkApp (mkConst ``List [0]) optTy) lit).toArray
  return out

def bytesLit (bs : List UInt8) : String :=
  s!"std::vector<std::uint8_t>\{{", ".intercalate (bs.map (toString ·.toNat))}}"

def maxMutants : Nat := 192

def tracesPerConfig : Nat := 10

def traceLength : Nat := 32

def rowsLit (rows : Array String) : String :=
  String.join (rows.toList.map fun r => s!"    {r},\n")

def blobLit (bs : Array UInt8) : String := Id.run do
  let mut out := ""
  let mut i := 0
  while i < bs.size do
    let line := (bs.extract i (i + 24)).toList.map (toString ·.toNat)
    out := out ++ "    " ++ ", ".intercalate line ++ ",\n"
    i := i + 24
  return out

def mutants (bs : List UInt8) : Array (List UInt8) := Id.run do
  let mut out := ((List.range bs.length).map bs.take).toArray
  out := out.push (bs ++ [0])
  for i in [0:bs.length] do
    let b := bs[i]!
    for v in [0, 0xff, b + 1] do
      if v != b then out := out.push (bs.set i v)
  return out

def runtime : String := include_str "runtime.hpp"

unsafe def generate (specName : Name) (outDir : System.FilePath) : MetaM Unit := do
  Styx.Audit.audit specName
  let info ← getConstInfo specName
  let specTy ← whnfR info.type
  let isRelational := specTy.isAppOf `Styx.RelationalSpec
  unless specTy.isAppOf `Styx.StateMachineSpec || isRelational do
    throwError "styx-codegen: `{specName}` is neither a Styx.StateMachineSpec nor a Styx.RelationalSpec"
  let a := specTy.getAppArgs
  let configTy ← unfoldAbbrevs a[0]!
  let opTy ← unfoldAbbrevs a[2]!
  let responseTy ← unfoldAbbrevs a[3]!
  let observableTy ← unfoldAbbrevs a[4]!
  let initErrTy ← unfoldAbbrevs a[5]!
  let stateTy := a[1]!
  let hasEq := (← Meta.synthInstance? (← mkAppM ``BEq #[stateTy])).isSome
  let hasHash := (← Meta.synthInstance? (← mkAppM ``Hashable #[stateTy])).isSome
  let hasSilent := (← Meta.synthInstance? (← mkAppM `Styx.SpecSilent #[stateTy, opTy])).isSome
  let specPrefix := specName.getPrefix
  let base ← lastName specPrefix
  let file := snake base
  let ns := s!"styx::{file}"
  let go : M (String × String) := do
    let roles := #[("Config", configTy), ("Op", opTy), ("Response", responseTy),
      ("Observable", observableTy), ("InitError", initErrTy)]
    let mut roleTys := #[]
    for (r, ty) in roles do
      roleTys := roleTys.push (r, ← cppType ty)
    let st ← get
    let mut types := ""
    for t in st.order do
      warnRenamed t
      types := types ++ (← emitType t)
    let mut aliases := ""
    for (r, c) in roleTys do
      aliases := aliases ++ s!"using {r} = {cppQualify ns c};\n"
    let guard := s!"STYX_{file.toUpper}_CONTRACT_HPP"
    let contract :=
      s!"#ifndef {guard}\n#define {guard}\n\n#include <concepts>\n#include <cstdint>\n#include <expected>\n#include <optional>\n#include <string>\n#include <variant>\n#include <vector>\n\n" ++
      s!"namespace {ns} \{\n\n{types}namespace spec \{\n{aliases}}\n\n" ++
      "[[nodiscard]] std::vector<std::uint8_t> spec_input(const spec::Op& op);\n\n" ++
      "template <class T>\nconcept Implementation =\n    std::movable<T> &&\n" ++
      "    requires(const spec::Config& config) {\n      { T::create(config) } -> std::same_as<std::expected<T, spec::InitError>>;\n    } &&\n" ++
      "    requires(T& machine, const spec::Op& op) {\n      { machine.step(op) } -> std::same_as<spec::Response>;\n    } &&\n" ++
      "    requires(const T& machine) {\n      { machine.observe() } -> std::same_as<spec::Observable>;\n    };\n\n}\n\n" ++
      s!"#endif\n"
    let mut codecs := ""
    for t in st.order do
      codecs := codecs ++ (← emitCodec ns t (opTy.isConstOf t.name))
    let mut golden := ""
    let mut mutation := ""
    let mut tables := ""
    let mut blob : Array UInt8 := #[]
    let mut tys : Array Expr := #[]
    for ty in roles.map (·.2) ++ st.order.map (mkConst ·.name) do
      unless tys.contains ty do tys := tys.push ty
    let mut tyIdx := 0
    for ty in tys do
      let cty := cppQualify ns (← cppType ty)
      let ss ← samples ns ty
      let encoded ← evalByteLists (← ss.mapM fun (e, _) => mkAppM `Styx.WireCodec.encode #[e])
      let label := s!"{← ppExpr ty}"
      let mut ms : Array (List UInt8) := #[]
      let mut seen : Std.HashSet (List UInt8) := Std.HashSet.ofList encoded.toList
      for i in [0:ss.size] do
        golden := golden ++ s!"  failures += styx::check_golden<{cty}>(\"{label}#{i}\", {ss[i]!.2}, {bytesLit encoded[i]!});\n"
        for m in mutants encoded[i]! do
          unless seen.contains m do
            seen := seen.insert m
            ms := ms.push m
      let stride := (ms.size + maxMutants - 1) / maxMutants
      let picked := (Array.range ms.size).filterMap fun j => if j % (max stride 1) == 0 then ms[j]? else none
      let results ← evalReencode ty picked
      let mut rows := #[]
      for j in [0:picked.size] do
        let (ok, re) := match results[j]! with
          | some r => ("true", r)
          | none => ("false", [])
        let inOff := blob.size
        blob := blob ++ picked[j]!.toArray
        let reOff := blob.size
        blob := blob ++ re.toArray
        rows := rows.push s!"\{{inOff}, {picked[j]!.length}, {reOff}, {re.length}, {ok}}"
      tables := tables ++ s!"inline constexpr std::array<styx::MutantRow, {rows.size}> kMutants{tyIdx}\{\{\n{rowsLit rows}}};\n\n"
      mutation := mutation ++ s!"  failures += styx::check_mutants<{cty}>(\"{label}\", kVectors, kMutants{tyIdx});\n"
      tyIdx := tyIdx + 1
    let mut traceRows := #[]
    if !isRelational then
      let cfgs := (← samples ns configTy).extract 0 6
      let ops ← samples ns opTy
      let n := ops.size
      let mut seed := 0x5eed
      for (c, _) in cfgs do
        for _ in [0:tracesPerConfig] do
          let mut seq := []
          for _ in [0:traceLength] do
            seed := lcgNext seed
            seq := seq ++ [ops[lcgPick seed n]!.1]
          let opsLit ← mkListLit opTy seq
          let tr ← mkAppM `Styx.StateMachineSpec.encodeTrace #[c, opsLit]
          let tx ← mkAppM `Styx.StateMachineSpec.transcript #[mkConst specName, c, opsLit]
          let r ← evalByteLists #[tr, tx]
          let tOff := blob.size
          blob := blob ++ r[0]!.toArray
          let xOff := blob.size
          blob := blob ++ r[1]!.toArray
          traceRows := traceRows.push s!"\{{tOff}, {r[0]!.length}, {xOff}, {r[1]!.length}}"
    tables := tables ++ s!"inline constexpr std::array<styx::TraceRow, {traceRows.size}> kTraces\{\{\n{rowsLit traceRows}}};\n\n"
    let traces := "  failures += styx::check_traces(kVectors, kTraces, [](std::span<const std::uint8_t> bytes) { return run_bytes<T>(bytes); });\n"
    tables := s!"inline constexpr std::array<std::uint8_t, {blob.size}> kVectors\{\{\n{blobLit blob}}};\n\n" ++ tables
    let relFlag := if isRelational then "true" else "false"
    let eqFlag := if hasEq then "true" else "false"
    let silentFlag := if hasSilent then "true" else "false"
    let hashFlag := if hasHash then "true" else "false"
    let harness :=
      s!"#pragma once\n\n#include \"{file}_contract.hpp\"\n\n{runtime}\nnamespace styx \{\n\n{codecs}}\n\n" ++
      s!"namespace {ns} \{\n\n" ++
      "struct Trace {\n  spec::Config config{};\n  std::vector<spec::Op> ops;\n};\n\n" ++
      s!"struct Harness \{\n  using Config = spec::Config;\n  using Op = spec::Op;\n  using Response = spec::Response;\n  using Observable = spec::Observable;\n  using InitError = spec::InitError;\n  static constexpr bool relational = {relFlag};\n  static constexpr bool spec_can_be_silent = {silentFlag};\n  static constexpr bool state_has_beq = {eqFlag};\n  static constexpr bool state_has_hashable = {hashFlag};\n  static constexpr std::string_view name = \"{file}\";\n};\n\n" ++
      "[[nodiscard]] inline std::optional<Trace> decode_trace(std::span<const std::uint8_t> bytes) {\n  styx::ByteCursor in(bytes);\n  auto config = styx::Codec<spec::Config>::decode(in);\n  if (!config) return std::nullopt;\n  Trace trace{*config, {}};\n  while (!in.at_end()) {\n    auto op = styx::Codec<spec::Op>::decode(in);\n    if (!op) return std::nullopt;\n    trace.ops.push_back(*op);\n  }\n  return trace;\n}\n\n" ++
      "template <Implementation T>\n[[nodiscard]] std::vector<std::uint8_t> execute_trace(const Trace& trace) {\n  std::vector<std::uint8_t> out;\n  auto created = T::create(trace.config);\n  if (!created) {\n    out.push_back(1);\n    styx::Codec<spec::InitError>::encode(out, created.error());\n    return out;\n  }\n  out.push_back(0);\n  T& machine = *created;\n  styx::Codec<spec::Observable>::encode(out, std::as_const(machine).observe());\n  for (const auto& op : trace.ops) {\n    styx::Codec<spec::Response>::encode(out, machine.step(op));\n    styx::Codec<spec::Observable>::encode(out, std::as_const(machine).observe());\n  }\n  return out;\n}\n\n" ++
      "template <Implementation T>\n[[nodiscard]] std::optional<std::vector<std::uint8_t>> run_bytes(std::span<const std::uint8_t> bytes) {\n  auto trace = decode_trace(bytes);\n  if (!trace) return std::nullopt;\n  return execute_trace<T>(*trace);\n}\n\n" ++
      tables ++
      s!"[[nodiscard]] inline int run_golden_tests() \{\n  int failures = 0;\n{golden}  return failures;\n}\n\n" ++
      s!"[[nodiscard]] inline int run_mutation_tests() \{\n  int failures = 0;\n{mutation}  return failures;\n}\n\n" ++
      s!"template <Implementation T>\n[[nodiscard]] int run_trace_tests() \{\n  int failures = 0;\n{traces}  return failures;\n}\n\n}\n"
    return (contract, harness)
  let ((contract, harness), _) ← go.run { ns }
  IO.FS.createDirAll outDir
  IO.FS.writeFile (outDir / s!"{file}_contract.hpp") contract
  IO.FS.writeFile (outDir / s!"{file}_harness.hpp") harness

unsafe def explain (specName : Name) (trace impl : List UInt8) : MetaM String := do
  let info ← getConstInfo specName
  let specTy ← whnfR info.type
  let fnName := if specTy.isAppOf `Styx.RelationalSpec then `Styx.Explain.explainRelational else `Styx.Explain.explain
  let e ← mkAppM fnName #[mkConst specName, toExpr trace, toExpr impl]
  let out ← evalExpr String (mkConst ``String) e
  return out.replace s!"{specName.getPrefix}." ""

unsafe def summarize (specName : Name) (traces : List (List UInt8)) : MetaM (List String) := do
  let e ← mkAppM `Styx.Explain.summaries #[mkConst specName, toExpr traces]
  let lines ← evalExpr (List String) (mkApp (mkConst ``List [0]) (mkConst ``String)) e
  return lines.map (·.replace s!"{specName.getPrefix}." "")

unsafe def explainHistory (specName : Name) (hist : List UInt8) (maxSteps : Nat) : MetaM String := do
  let info ← getConstInfo specName
  let specTy ← whnfR info.type
  let fnName ←
    if specTy.isAppOf `Styx.RelationalSpec then pure `Styx.Explain.explainHistoryRelational
    else if specTy.isAppOf `Styx.StateMachineSpec then pure `Styx.Explain.explainHistory
    else throwError "styx-codegen: `{specName}` is not a StateMachineSpec or RelationalSpec"
  let e ← mkAppM fnName #[mkConst specName, toExpr hist, toExpr maxSteps]
  let out ← evalExpr String (mkConst ``String) e
  return out.replace s!"{specName.getPrefix}." ""

end StyxCodegen

def specImports (spec : String) : IO (Array Import) := do
  let mod := spec.toName.getPrefix
  if mod.isAnonymous || mod.getRoot == `Styx then return #[{ module := `Styx }]
  let olean ← try findOLean mod catch _ => pure ""
  unless ← olean.pathExists do
    throw <| IO.userError s!"module `{mod}` of `{spec}` is not built (looked for {olean})"
  return #[{ module := `Styx }, { module := mod }]

unsafe def runMeta {α : Type} (spec : String) (x : MetaM α) : IO (Except String α) := do
  initSearchPath (← findSysroot)
  enableInitializersExecution
  let imports ← match ← (specImports spec).toBaseIO with
    | .ok i => pure i
    | .error e => return .error (toString e)
  let env ← importModules imports {} (loadExts := true)
  let opts : Options := maxRecDepth.set {} 65536
  let ctx : Core.Context :=
    { fileName := "<styx-codegen>", fileMap := default, maxHeartbeats := 0, maxRecDepth := 65536, options := opts }
  match ← (x.run' {} {}).toIO ctx { env } |>.toBaseIO with
  | .ok (a, _) => return .ok a
  | .error e => return .error (toString e)

def readBytes (path : String) : IO (List UInt8) := do
  if ← System.FilePath.pathExists path then return (← IO.FS.readBinFile path).data.toList
  return []

unsafe def main (args : List String) : IO UInt32 := do
  let res ← match args with
    | ["--explain", spec, trace] => runMeta spec do
        let s ← StyxCodegen.explain spec.toName (← readBytes trace) []
        IO.print s
    | ["--explain", spec, trace, impl] => runMeta spec do
        let s ← StyxCodegen.explain spec.toName (← readBytes trace) (← readBytes impl)
        IO.print s
    | ["--summarize", spec, list, out] => runMeta spec do
        let traces ← (← IO.FS.lines list).toList.mapM fun p => readBytes p
        let lines ← StyxCodegen.summarize spec.toName traces
        IO.FS.writeFile out (String.join (lines.map (· ++ "\n")))
    | ["--explain-history", spec, hist] =>
        unless ← System.FilePath.pathExists hist do
          IO.eprintln s!"styx-codegen: history file not found: {hist}"
          return 2
        runMeta spec do
          let s ← StyxCodegen.explainHistory spec.toName (← readBytes hist) 200000
          IO.print s
    | ["--explain-history", spec, hist, steps] =>
        unless ← System.FilePath.pathExists hist do
          IO.eprintln s!"styx-codegen: history file not found: {hist}"
          return 2
        match steps.toNat? with
        | none =>
          IO.eprintln s!"styx-codegen: invalid max-steps `{steps}`"
          return 2
        | some n => runMeta spec do
            let s ← StyxCodegen.explainHistory spec.toName (← readBytes hist) n
            IO.print s
    | [spec, out] => runMeta spec (StyxCodegen.generate spec.toName out)
    | _ =>
      IO.eprintln "usage: styx-codegen <spec-decl> <out-dir> | --explain <spec-decl> <trace> [impl-transcript] | --summarize <spec-decl> <trace-list> <out> | --explain-history <spec-decl> <history> [max-steps]"
      return 2
  match res with
  | .ok _ => return 0
  | .error e => IO.eprintln s!"styx-codegen: {e}"; return 1

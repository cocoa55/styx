module

public import Styx.Spec
public import Styx.Linearize

@[expose] public section

namespace Styx.Explain

open WireCodec
open Styx.Linearize

variable {Config State Op Response Observable InitErr : Type}
  [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]

def escapeByte (b : UInt8) : String :=
  if b == 92 then "\\\\"
  else if b == 34 then "\\\""
  else if b == 13 then "\\r"
  else if b == 10 then "\\n"
  else if b == 9 then "\\t"
  else if 32 ≤ b ∧ b < 127 then (Char.ofNat b.toNat).toString
  else
    let h := Nat.toDigits 16 b.toNat
    "\\x" ++ String.ofList (if h.length < 2 then '0' :: h else h)

def parseNums : List Char → Nat → List Nat → Bool → Option (List Nat × List Char)
  | ']' :: rest, cur, acc, true => some (acc ++ [cur], rest)
  | ',' :: ' ' :: rest, cur, acc, true => parseNums rest 0 (acc ++ [cur]) false
  | c :: rest, cur, acc, _ =>
    if c.isDigit && cur < 1000 then parseNums rest (cur * 10 + (c.toNat - 48)) acc true else none
  | [], _, _, _ => none

def textLike (ns : List Nat) : Bool :=
  ns.length ≥ 3 && ns.all (· < 256) && ns.any (fun n => (65 ≤ n && n ≤ 90) || (97 ≤ n && n ≤ 122)) &&
    ns.all fun n => (32 ≤ n && n < 127) || n == 9 || n == 10 || n == 13 || n ≥ 128 || n == 0

def bytesText (ns : List Nat) : String :=
  "\"" ++ String.join (ns.map fun n => escapeByte n.toUInt8) ++ "\""

def prettyChars : Nat → List Char → String → String
  | 0, cs, acc => acc ++ String.ofList cs
  | _, [], acc => acc
  | f + 1, '[' :: rest, acc =>
    match parseNums rest 0 [] false with
    | some (ns, r) => if textLike ns then prettyChars f r (acc ++ bytesText ns) else prettyChars f rest (acc.push '[')
    | none => prettyChars f rest (acc.push '[')
  | f + 1, c :: rest, acc => prettyChars f rest (acc.push c)

def prettyBytes (s : String) : String := prettyChars s.length s.toList ""

def fmt {α : Type} [Repr α] (x : α) : String := prettyBytes ((repr x).pretty 100000)

def decodeOps : Nat → List UInt8 → Except String (List Op)
  | _, [] => .ok []
  | 0, _ => .error "trace too long"
  | fuel + 1, bs =>
    match decode (α := Op) bs with
    | .error e => .error e
    | .ok (op, rest) => (decodeOps fuel rest).map (op :: ·)

inductive Outcome (Response Observable InitErr : Type) where
  | rejected (e : InitErr)
  | started (obs : Observable) (steps : List (Response × Observable))

def runSpec (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (c : Config) (ops : List Op) : Outcome Response Observable InitErr :=
  match spec.init c with
  | .error e => .rejected e
  | .ok s =>
    let rec go : State → List Op → List (Response × Observable)
      | _, [] => []
      | s, op :: rest =>
        let (s', r) := spec.step s op
        (r, spec.observe s') :: go s' rest
    .started (spec.observe s) (go s ops)

def decodeSteps : Nat → List UInt8 → List (Response × Observable)
  | 0, _ => []
  | n + 1, bs =>
    match decode (α := Response) bs with
    | .error _ => []
    | .ok (r, rest) =>
      match decode (α := Observable) rest with
      | .error _ => []
      | .ok (o, rest') => (r, o) :: decodeSteps n rest'

def decodeImpl (n : Nat) : List UInt8 → Option (Outcome Response Observable InitErr)
  | 1 :: bs =>
    match decode (α := InitErr) bs with
    | .ok (e, _) => some (.rejected e)
    | .error _ => none
  | 0 :: bs =>
    match decode (α := Observable) bs with
    | .ok (o, rest) => some (.started o (decodeSteps n rest))
    | .error _ => none
  | _ => none

variable [Repr Config] [Repr Op] [Repr Response] [Repr Observable] [Repr InitErr] [SpecInput? Op] [SpecSilent? State Op]

def silentNote (s : State) (op : Op) : String :=
  if SpecSilent?.silent? s op then "   (the docs don't say: the spec's answer is a guess)" else ""

def silentNotes (spec : StateMachineSpec Config State Op Response Observable InitErr) (c : Config) (ops : List Op) :
    List String :=
  match spec.init c with
  | .error _ => []
  | .ok s =>
    let rec go : State → List Op → List String
      | _, [] => []
      | s, op :: rest => silentNote s op :: go (spec.step s op).1 rest
    go s ops

def inputLine (op : Op) : String :=
  match SpecInput?.input? op with
  | none => ""
  | some bytes => s!"      input \"{String.join (bytes.map escapeByte)}\"\n"

def describe (o : Outcome Response Observable InitErr) : String :=
  match o with
  | .rejected e => s!"init rejected {fmt e}"
  | .started obs _ => s!"observe {fmt obs}"

def stepLine (r : Response) (o : Observable) : String := s!"{fmt r}, observe {fmt o}"

def explain (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (trace impl : List UInt8) : String := Id.run do
  let .ok (c, rest) := decode (α := Config) trace | return "styx explain: cannot decode config\n"
  let .ok ops := decodeOps (Op := Op) trace.length rest | return "styx explain: cannot decode ops\n"
  let expected := runSpec spec c ops
  let actual : Option (Outcome Response Observable InitErr) :=
    if impl.isEmpty then none else decodeImpl ops.length impl
  let implNote := if impl.isEmpty then "  (implementation produced no transcript)\n" else ""
  let mut out := s!"config {fmt c}\n{implNote}"
  let initSame := match expected, actual with
    | .rejected e, some (.rejected e') => encode e == encode e'
    | .started o _, some (.started o' _) => encode o == encode o'
    | _, _ => false
  out := out ++ s!"init  spec  {describe expected}\n"
  if let some a := actual then
    out := out ++ s!"      impl  {describe a}{if initSame then "" else "   <-- diverges"}\n"
  let .started _ specSteps := expected | return out
  let implSteps := match actual with
    | some (.started _ ss) => ss
    | _ => []
  let mut diverged := actual.isSome && !initSame
  let notes := silentNotes spec c ops
  for ((op, (r, o)), i) in (ops.zip specSteps).zipIdx do
    out := out ++ s!"op {i + 1}  {fmt op}{notes[i]?.getD ""}\n" ++ inputLine op
    out := out ++ s!"      spec  {stepLine r o}\n"
    match implSteps[i]? with
    | some (r', o') =>
      let same := encode r == encode r' && encode o == encode o'
      let mark := if !same && !diverged then "   <-- diverges" else ""
      if !same then diverged := true
      out := out ++ s!"      impl  {stepLine r' o'}{mark}\n"
    | none =>
      if actual.isSome && !diverged then
        out := out ++ "      impl  (no output: crashed or threw here)   <-- diverges\n"
        diverged := true
  return out

def explainRelational (spec : RelationalSpec Config State Op Response Observable InitErr)
    (trace impl : List UInt8) : String := Id.run do
  let .ok (c, rest) := decode (α := Config) trace | return "styx explain: cannot decode config\n"
  let .ok ops := decodeOps (Op := Op) trace.length rest | return "styx explain: cannot decode ops\n"
  let actual : Option (Outcome Response Observable InitErr) :=
    if impl.isEmpty then none else decodeImpl ops.length impl
  let implNote := if impl.isEmpty then "  (implementation produced no transcript)\n" else ""
  let mut out := s!"config {fmt c}\n{implNote}"
  match spec.init c with
  | .error e =>
    out := out ++ s!"init  spec  init rejected {fmt e}\n"
    if let some a := actual then
      let same := match a with | .rejected e' => encode e == encode e' | _ => false
      out := out ++ s!"      impl  {describe a}{if same then "" else "   <-- diverges"}\n"
    return out
  | .ok s0 =>
    let o0 := spec.observe s0
    out := out ++ s!"init  spec  observe {fmt o0}\n"
    let initSame := match actual with
      | some (.started o0' _) => encode o0 == encode o0'
      | _ => false
    if let some a := actual then
      out := out ++ s!"      impl  {describe a}{if initSame then "" else "   <-- diverges"}\n"
    let implSteps := match actual with
      | some (.started _ ss) => ss
      | _ => []
    let mut cur := s0
    let mut diverged := actual.isSome && !initSame
    for (op, i) in ops.zipIdx do
      let note := if diverged then "" else silentNote cur op
      out := out ++ s!"op {i + 1}  {fmt op}{note}\n" ++ inputLine op
      match implSteps[i]? with
      | some (r', o') =>
        if diverged then
          out := out ++ s!"      impl  {stepLine r' o'}\n"
        else
          match spec.check cur op r' with
          | none =>
            out := out ++ "      spec  REJECTED response by check(state, op, resp)\n"
            out := out ++ s!"      impl  {stepLine r' o'}   <-- diverges\n"
            diverged := true
          | some next =>
            cur := next
            let expectedObs := spec.observe cur
            let obsSame := encode expectedObs == encode o'
            out := out ++ s!"      spec  ACCEPTED response, observe {fmt expectedObs}\n"
            let mark := if obsSame then "" else "   <-- diverges"
            if !obsSame then diverged := true
            out := out ++ s!"      impl  {stepLine r' o'}{mark}\n"
      | none =>
        if actual.isSome && !diverged then
          out := out ++ "      impl  (no output: crashed or threw here)   <-- diverges\n"
          diverged := true
    return out

def summary (Config Op : Type) [WireCodec Config] [WireCodec Op] [Repr Config] [Repr Op] (trace : List UInt8) : String :=
  match decode (α := Config) trace with
  | .error _ => "(cannot decode config)"
  | .ok (c, rest) =>
    match decodeOps (Op := Op) trace.length rest with
    | .error _ => "(cannot decode ops)"
    | .ok ops => ((" ; ".intercalate (ops.map fmt) ++ s!"   with {fmt c}").replace "\n" " ").replace "\t" " "

class Summarize (Spec : Type) where
  summary : Spec → List UInt8 → String

instance : Summarize (StateMachineSpec Config State Op Response Observable InitErr) := ⟨fun _ => summary Config Op⟩

instance : Summarize (RelationalSpec Config State Op Response Observable InitErr) := ⟨fun _ => summary Config Op⟩

def summaries {Spec : Type} [Summarize Spec] (spec : Spec) (traces : List (List UInt8)) : List String :=
  traces.map (Summarize.summary spec)

def fmtRefs (refs : Array OpRef) : String :=
  if refs.isEmpty then "(empty)"
  else " -> ".intercalate (refs.toList.map fun r => s!"T{r.tid}#{r.seq}")

def timelineBounds {Op Response : Type} (threads : Array (Array (RecordedOp Op Response))) :
    Option (UInt64 × UInt64) :=
  Id.run do
    let mut bounds : Option (UInt64 × UInt64) := none
    for ops in threads do
      for e in ops do
        let eLo := if e.invTs ≤ e.retTs then e.invTs else e.retTs
        let eHi := if e.invTs ≤ e.retTs then e.retTs else e.invTs
        bounds := match bounds with
          | none => some (eLo, eHi)
          | some (lo, hi) =>
            some (if eLo < lo then eLo else lo, if eHi > hi then eHi else hi)
    return bounds

def renderBar (width : Nat) (minTs maxTs invTs retTs : UInt64) : String := Id.run do
  let w := if width < 4 then 4 else width
  if invTs > retTs then
    return String.ofList (List.replicate w '!')
  let span := maxTs.toNat - minTs.toNat
  let (c0, c1) :=
    if span == 0 then (0, 0)
    else
      let a := ((invTs.toNat - minTs.toNat) * (w - 1)) / span
      let b := ((retTs.toNat - minTs.toNat) * (w - 1)) / span
      (min a (w - 1), min (max a b) (w - 1))
  let mut s := ""
  for col in [0:w] do
    if col < c0 || col > c1 then s := s.push '.'
    else if col == c0 && col == c1 then s := s.push '|'
    else if col == c0 then s := s.push '['
    else if col == c1 then s := s.push ']'
    else s := s.push '='
  return s

def explainHistoryCore {Config Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [Repr Config] [Repr Op] [Repr Response] [Repr Observable] [Repr InitErr] [SpecInput? Op]
    (histBytes : List UInt8)
    (maxSteps : Nat)
    (check : History Config Op Response Observable InitErr → Nat → Verdict Op Response Observable InitErr) :
    String := Id.run do
  let hist ← match decodeHistory (Config := Config) (Op := Op) (Response := Response)
      (Observable := Observable) (InitErr := InitErr) histBytes with
    | .error e => return s!"styx explain-history: cannot decode history ({e})\n"
    | .ok h => pure h
  let mut out := s!"config {fmt hist.config}\n"
  match hist.outcome with
  | .rejected err =>
    out := out ++ s!"init  impl  rejected {fmt err}\n"
  | .started initObs threads finalObs =>
    out := out ++ s!"init  impl  observe {fmt initObs}\n"
    let (minTs, maxTs) := (timelineBounds threads).getD (0, 0)
    for t in [0:threads.size] do
      if let some ops := threads[t]? then
        out := out ++ s!"thread {t} ({ops.size} op(s)):\n"
        for s in [0:ops.size] do
          if let some e := ops[s]? then
            let bar := renderBar 32 minTs maxTs e.invTs e.retTs
            let tag := s!"T{t}#{s}"
            let pad := String.ofList (List.replicate (if tag.length < 6 then 6 - tag.length else 1) ' ')
            out := out ++ s!"  {tag}{pad} {bar}  [{e.invTs}..{e.retTs}]  {fmt e.op} -> {fmt e.resp}\n"
            out := out ++ inputLine e.op
    out := out ++ s!"end   impl  observe {fmt finalObs}\n"
  match check hist maxSteps with
  | .linearizable witness =>
    out := out ++ "verdict: linearizable\n"
    out := out ++ s!"  witness: {fmtRefs witness}\n"
  | .unknown detail =>
    out := out ++ s!"verdict: unknown (step budget {detail.maxSteps} exhausted)\n"
    if !detail.hasStateEq && !detail.hasStateHash then
      out := out ++ "  memoization: DISABLED (State lacks BEq; linearizability search is unmemoized — add deriving BEq, Hashable to State)\n"
    else if !detail.hasStateEq then
      out := out ++ "  memoization: DISABLED (State lacks BEq; linearizability search is unmemoized — add deriving BEq to State)\n"
    else if !detail.hasStateHash then
      out := out ++ s!"  memoization: WEAK HASH (State has BEq but lacks Hashable — falling back to observe() hash; add deriving Hashable to State) ({detail.statesVisited} distinct (pos, state) state(s) visited)\n"
    else
      out := out ++ s!"  memoization: enabled ({detail.statesVisited} distinct (pos, state) state(s) visited)\n"
    out := out ++ s!"  deepest valid prefix ({detail.bestPrefix.size}/{detail.totalOps} op(s)): {fmtRefs detail.bestPrefix}\n"
    out := out ++ s!"  spec observe after prefix: {fmt detail.obsAtPrefix}\n"
  | .malformedHistory reason =>
    out := out ++ s!"verdict: malformed history ({reason})\n"
  | .nonLinearizable detail =>
    out := out ++ "verdict: NOT linearizable\n"
    match detail with
    | .initRejectedMismatch specErr implErr =>
      out := out ++ s!"  init  spec  rejected {fmt specErr}\n"
      out := out ++ s!"        impl  rejected {fmt implErr}   <-- diverges\n"
    | .initExpectedReject specErr implObs =>
      out := out ++ s!"  init  spec  rejected {fmt specErr}\n"
      out := out ++ s!"        impl  observe {fmt implObs}   <-- diverges\n"
    | .initUnexpectedReject specObs implErr =>
      out := out ++ s!"  init  spec  observe {fmt specObs}\n"
      out := out ++ s!"        impl  rejected {fmt implErr}   <-- diverges\n"
    | .initObsMismatch specObs implObs =>
      out := out ++ s!"  init  spec  observe {fmt specObs}\n"
      out := out ++ s!"        impl  observe {fmt implObs}   <-- diverges\n"
    | .stuckAtFrontier prefixOps obsAtPrefix ready =>
      out := out ++ s!"  longest valid prefix ({prefixOps.size} op(s)): {fmtRefs prefixOps}\n"
      out := out ++ s!"  spec observe after prefix: {fmt obsAtPrefix}\n"
      out := out ++ "  stuck frontier (no ready op can advance):\n"
      for rf in ready do
        out := out ++ s!"    T{rf.tid}#{rf.seq}  {fmt rf.op}\n"
        out := out ++ inputLine rf.op
        match rf.expected with
        | some exp => out := out ++ s!"      spec  {fmt exp}\n"
        | none => out := out ++ "      spec  REJECTED by check(state, op, resp)\n"
        out := out ++ s!"      impl  {fmt rf.actual}   <-- blocks linearization\n"
    | .quiescentObserveMismatch witness expectedObs actualObs =>
      out := out ++ s!"  all {witness.size} op(s) linearized: {fmtRefs witness}\n"
      out := out ++ "  quiescent observe mismatch:\n"
      out := out ++ s!"    spec  {fmt expectedObs}\n"
      out := out ++ s!"    impl  {fmt actualObs}   <-- diverges\n"
  return out

def explainHistory {Config State Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [Repr Config] [Repr Op] [Repr Response] [Repr Observable] [Repr InitErr] [SpecInput? Op]
    [StateEq? State] [StateHash? State]
    (spec : StateMachineSpec Config State Op Response Observable InitErr)
    (hist : List UInt8) (maxSteps : Nat := 200000) : String :=
  explainHistoryCore hist maxSteps (fun h n => checkHistory spec h n)

def explainHistoryRelational {Config State Op Response Observable InitErr : Type}
    [WireCodec Config] [WireCodec Op] [WireCodec Response] [WireCodec Observable] [WireCodec InitErr]
    [Repr Config] [Repr Op] [Repr Response] [Repr Observable] [Repr InitErr] [SpecInput? Op]
    [StateEq? State] [StateHash? State]
    (spec : RelationalSpec Config State Op Response Observable InitErr)
    (hist : List UInt8) (maxSteps : Nat := 200000) : String :=
  explainHistoryCore hist maxSteps (fun h n => checkHistoryRelational spec h n)

end Styx.Explain

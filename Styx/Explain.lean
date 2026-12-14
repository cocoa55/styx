module

public import Styx.Spec

@[expose] public section

namespace Styx.Explain

open WireCodec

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

variable [Repr Config] [Repr Op] [Repr Response] [Repr Observable] [Repr InitErr] [SpecInput? Op]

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
  for ((op, (r, o)), i) in (ops.zip specSteps).zipIdx do
    out := out ++ s!"op {i + 1}  {fmt op}\n" ++ inputLine op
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
      out := out ++ s!"op {i + 1}  {fmt op}\n" ++ inputLine op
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

end Styx.Explain

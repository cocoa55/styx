module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Styx.Parser

def bytes (s : String) : List UInt8 := s.toUTF8.toList

def isDigit (b : UInt8) : Bool := 48 ≤ b && b ≤ 57
def isAlpha (b : UInt8) : Bool := (65 ≤ b && b ≤ 90) || (97 ≤ b && b ≤ 122)
def isHex (b : UInt8) : Bool := isDigit b || (65 ≤ b && b ≤ 70) || (97 ≤ b && b ≤ 102)
def hexVal (b : UInt8) : Nat :=
  if b ≤ 57 then b.toNat - 48 else if b ≤ 70 then b.toNat - 55 else b.toNat - 87
def isVchar (b : UInt8) : Bool := 33 ≤ b && b ≤ 126
def isWs (b : UInt8) : Bool := b == 32 || b == 9
def isCtl (b : UInt8) : Bool := b < 32 || b == 127
def isObsText (b : UInt8) : Bool := b ≥ 128
def isTchar (b : UInt8) : Bool :=
  isDigit b || isAlpha b || [33, 35, 36, 37, 38, 39, 42, 43, 45, 46, 94, 95, 96, 124, 126].contains b.toNat
def isFieldVchar (b : UInt8) : Bool := isVchar b || isObsText b

inductive Step (α : Type) where
  | ok (a : α) (rest : List UInt8)
  | more
  | bad
  deriving Repr, BEq

def Step.bind {α β : Type} : Step α → (α → List UInt8 → Step β) → Step β
  | .ok a r, f => f a r
  | .more, _ => .more
  | .bad, _ => .bad

def skipWs : List UInt8 → List UInt8
  | b :: rest => if isWs b then skipWs rest else b :: rest
  | [] => []

def eol (bareLf : Bool) : List UInt8 → Step Unit
  | [] | [13] => .more
  | 13 :: 10 :: rest => .ok () rest
  | 10 :: rest => if bareLf then .ok () rest else .bad
  | _ => .bad

def run (p : UInt8 → Bool) : List UInt8 → List UInt8 → Step (List UInt8)
  | [], _ => .more
  | b :: rest, acc => if p b then run p rest (acc ++ [b]) else .ok acc (b :: rest)

def run1 (p : UInt8 → Bool) (s : List UInt8) : Step (List UInt8) :=
  (run p s []).bind fun xs r => if xs.isEmpty then .bad else .ok xs r

def token (s : List UInt8) : Step (List UInt8) := run1 isTchar s

def hexNum (s : List UInt8) : Step Nat :=
  (run1 isHex s).bind fun xs r => .ok (xs.foldl (fun n b => n * 16 + hexVal b) 0) r

def decNum (s : List UInt8) : Step Nat :=
  (run1 isDigit s).bind fun xs r => .ok (xs.foldl (fun n b => n * 10 + (b.toNat - 48)) 0) r

def numBelow (base : Nat) (digit : UInt8 → Bool) (val : UInt8 → Nat) (lim : Nat) :
    List UInt8 → Nat → Bool → Step Nat
  | [], _, _ => .more
  | b :: r, n, any =>
    if digit b then
      let n' := n * base + val b
      if n' ≥ lim then .bad else numBelow base digit val lim r n' true
    else if any then .ok n (b :: r) else .bad

def hexBelow (lim : Nat) (s : List UInt8) : Step Nat := numBelow 16 isHex hexVal lim s 0 false

def decBelow (lim : Nat) (s : List UInt8) : Step Nat :=
  numBelow 10 isDigit (fun b => b.toNat - 48) lim s 0 false

def quoted : List UInt8 → Step Unit
  | [] | [92] => .more
  | 34 :: rest => .ok () rest
  | 92 :: b :: rest => if isWs b || isFieldVchar b then quoted rest else .bad
  | b :: rest => if isWs b || b == 33 || (35 ≤ b && b ≤ 91) || (93 ≤ b && b ≤ 126) || isObsText b
      then quoted rest else .bad

def quotedString : List UInt8 → Step Unit
  | 34 :: rest => quoted rest
  | [] => .more
  | _ => .bad

inductive Tok where
  | word (i : UInt8)
  | crlf | lf | cr | sp | htab | nul | del | high | ctl
  | colon | semi | comma | eq | dquote | bslash | slash | dot | dash | plus
  | zeros | digit (d : UInt8) | hexd | huge | long
  | byte (b : UInt8)
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Anchor where
  | any | lineStart | lineEnd | colon | semi | sp | eq | comma | slash | digit
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Edit where
  | insert (anchor : Anchor) (nth : UInt8) (tok : Tok)
  | replace (anchor : Anchor) (nth : UInt8) (tok : Tok)
  | delete (anchor : Anchor) (nth : UInt8) (len : UInt8)
  | dup (anchor : Anchor) (nth : UInt8) (len : UInt8)
  deriving Repr, BEq, DecidableEq, WireCodec

def Tok.render (dict : List String) : Tok → List UInt8
  | .word i => if dict.isEmpty then [] else bytes dict[i.toNat % dict.length]!
  | .crlf => [13, 10]
  | .lf => [10]
  | .cr => [13]
  | .sp => [32]
  | .htab => [9]
  | .nul => [0]
  | .del => [127]
  | .high => [0xC3, 0xBF]
  | .ctl => [1]
  | .colon => [58]
  | .semi => [59]
  | .comma => [44]
  | .eq => [61]
  | .dquote => [34]
  | .bslash => [92]
  | .slash => [47]
  | .dot => [46]
  | .dash => [45]
  | .plus => [43]
  | .zeros => bytes "0000000000000000000"
  | .digit d => [48 + d % 10]
  | .hexd => bytes "aF"
  | .huge => bytes "18446744073709551616"
  | .long => List.replicate 300 120
  | .byte b => [b]

def Anchor.hits (a : Anchor) (s : List UInt8) : List Nat :=
  let idx := List.range s.length
  let at? (p : UInt8 → Bool) := idx.filter fun i => p s[i]!
  match a with
  | .any => List.range (s.length + 1)
  | .lineStart => 0 :: (idx.filter fun i => s[i]! == 10).map (· + 1)
  | .lineEnd => idx.filter fun i => s[i]! == 13 || (s[i]! == 10 && (i == 0 || s[i - 1]! != 13))
  | .colon => at? (· == 58)
  | .semi => at? (· == 59)
  | .sp => at? isWs
  | .eq => at? (· == 61)
  | .comma => at? (· == 44)
  | .slash => at? (· == 47)
  | .digit => at? isDigit

def Anchor.pick (a : Anchor) (nth : UInt8) (s : List UInt8) : Nat :=
  match a.hits s with
  | [] => s.length
  | hs => hs[nth.toNat % hs.length]!

def Edit.apply (dict : List String) (s : List UInt8) : Edit → List UInt8
  | .insert a n t => let i := a.pick n s; s.take i ++ t.render dict ++ s.drop i
  | .replace a n t => let i := a.pick n s; s.take i ++ t.render dict ++ s.drop (i + 1)
  | .delete a n k => let i := a.pick n s; s.take i ++ s.drop (i + k.toNat % 8 + 1)
  | .dup a n k => let i := a.pick n s; s.take (i + k.toNat % 8 + 1) ++ s.drop i

def mutate (dict : List String) (s : List UInt8) (edits : List Edit) : List UInt8 :=
  edits.foldl (Edit.apply dict) s

inductive Status where
  | done | failed | incomplete
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Reply where
  | result (status : Status) (payload : List UInt8) (rest : List UInt8)
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Outcome where
  | ok (payload rest : List UInt8)
  | incomplete
  | bad
  deriving Repr, BEq, DecidableEq

structure Rules where
  strict : List UInt8 → Outcome
  lenient : List UInt8 → Outcome := strict
  mayReject : Bool := false

def Reply.outcome : Reply → Outcome
  | .result .done p r => .ok p r
  | .result .incomplete _ _ => .incomplete
  | .result .failed _ _ => .bad

def Rules.allows (r : Rules) (input : List UInt8) (got : Outcome) : Bool :=
  let s := r.strict input
  let l := r.lenient input
  match got with
  | .ok _ _ => got == s || got == l
  | .bad => s == .bad || l == .bad || r.mayReject
  | .incomplete => s == .incomplete || l == .incomplete || l == .bad

def check {Op : Type} (input : Op → List UInt8) (r : Rules) (n : Nat) (op : Op) (reply : Reply) : Option Nat :=
  if r.allows (input op) reply.outcome then some (n + 1) else none

def spec {Op : Type} [WireCodec Op] (input : Op → List UInt8) (r : Rules) :
    RelationalSpec Unit Nat Op Reply Unit Unit where
  init      := fun _ => .ok 0
  check     := check input r
  observe   := fun _ => ()
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_check := fun _ _ _ _ _ _ => trivial
  init_ok   := ⟨(), 0, rfl⟩

end Styx.Parser

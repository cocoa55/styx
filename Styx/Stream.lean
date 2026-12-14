module

@[expose] public section

namespace Styx

inductive Verdict where
  | strict | lenient | invalid
  deriving Repr, BEq, DecidableEq

def Verdict.join : Verdict → Verdict → Verdict
  | .invalid, _ | _, .invalid => .invalid
  | .lenient, _ | _, .lenient => .lenient
  | .strict, .strict => .strict

def Verdict.all (vs : List Verdict) : Verdict := vs.foldl Verdict.join .strict

structure StreamRules (Item Out : Type) where
  verdict : Item → Verdict
  exact : Item → Out → Bool
  loose : Item → Out → Bool
  closes : Item → Bool := fun _ => false

namespace StreamRules

variable {Item Out : Type}

def accepts (r : StreamRules Item Out) (mayRejectValid : Bool) : List Item → List Out → Bool → Bool
  | [], [], failed => !failed
  | item :: _, [], failed => failed && (mayRejectValid || r.verdict item != .strict)
  | item :: items, out :: outs, failed =>
    let ok := match r.verdict item with
      | .invalid => false
      | .strict => r.exact item out
      | .lenient => r.loose item out
    ok && (if r.closes item then outs.isEmpty else r.accepts mayRejectValid items outs failed)
  | [], _ :: _, _ => false

end StreamRules

end Styx

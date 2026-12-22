module

public import Styx.Spec
meta import Styx.Deriving
meta import Styx.RangeCmd

@[expose] public section

namespace Query

open Styx

structure Config where
  unit : Bool
  deriving Repr, BEq, WireCodec

abbrev Limit := UInt8
abbrev Limits := List Limit

inductive Cond where
  | below (limit : Limit)
  | isNull (negated : Bool)
  deriving Repr, BEq, WireCodec

inductive Filter where
  | one (a : Cond)
  | both (a b : Cond)
  | either (a b c : Cond)
  deriving Repr, BEq, WireCodec

cpp_range Cond.below limit (0, 200)

structure Bounds where
  low : Limit
  high : Limit
  deriving Repr, BEq, WireCodec

attribute [cpp_range(0, 9)] Bounds.low
cpp_favor Bounds.mk high [77]

inductive Op where
  | new
  | scan (filter : Filter)
  | within (bounds : Bounds)
  | extra (limits : Limits)
  deriving Repr, BEq, WireCodec

def Cond.matches (x : UInt8) : Cond → Bool
  | .below limit => x < limit
  | .isNull negated => negated

def Filter.matches (x : UInt8) : Filter → Bool
  | .one a => a.matches x
  | .both a b => a.matches x && b.matches x
  | .either a b c => a.matches x || b.matches x || c.matches x

def step (s : UInt32) : Op → UInt32 × Bool
  | .new => (s + 1, true)
  | .scan f => (s, f.matches 5)
  | .within b => (s, b.low < 10 && b.high != 77)
  | .extra ls => (s, ls.isEmpty)

def spec : StateMachineSpec Config UInt32 Op Bool UInt32 Unit where
  init      := fun c => if c.unit then .error () else .ok 0
  step      := step
  observe   := id
  Invariant := fun _ => True
  inv_init  := fun _ _ _ => trivial
  inv_step  := fun _ _ _ => trivial
  init_ok   := ⟨{ unit := false }, _, rfl⟩

end Query

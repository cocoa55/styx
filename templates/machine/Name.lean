module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace @Name@

open Styx

structure Config where
  capacity : UInt8
  deriving Repr, BEq, WireCodec

attribute [cpp_range(1, 8)] Config.capacity

inductive Op where
  | push (value : UInt16)
  | pop
  deriving Repr, BEq, WireCodec

structure State where
  capacity : Nat
  items : List UInt16

def init (c : Config) : Except Unit State :=
  if c.capacity == 0 then .error () else .ok { capacity := c.capacity.toNat, items := [] }

def step (s : State) : Op → State × Option UInt16
  | .push v => if s.items.length < s.capacity then ({ s with items := s.items ++ [v] }, none) else (s, some v)
  | .pop => match s.items with
    | [] => (s, none)
    | x :: rest => ({ s with items := rest }, some x)

def Invariant (s : State) : Prop := s.items.length ≤ s.capacity

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  unfold init at h
  split at h <;> cases h
  simp [Invariant]

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  cases op with
  | push v => simp only [step]; split <;> simp_all [Invariant]; omega
  | pop => simp only [step]; split <;> simp_all [Invariant]; omega

def spec : StateMachineSpec Config State Op (Option UInt16) UInt32 Unit where
  init      := init
  step      := step
  observe   := fun s => s.items.length.toUInt32
  Invariant := Invariant
  inv_init  := inv_init
  inv_step  := inv_step
  init_ok   := ⟨{ capacity := 1 }, _, rfl⟩

end @Name@

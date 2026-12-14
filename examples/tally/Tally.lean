module

public import Tally.Types

@[expose] public section

namespace Tally

structure State where
  limit : Nat
  total : Nat

def init (c : Config) : Except Unit State := .ok { limit := c.limit.toNat, total := 0 }

def tryAdd (s : State) (n : Nat) : State × Except Overflow UInt16 :=
  if s.total + n ≤ s.limit then ({ s with total := s.total + n }, .ok (UInt16.ofNat (s.total + n)))
  else (s, .error .overflow)

def step (s : State) : Op → State × Except Overflow UInt16
  | .add n => tryAdd s n.toNat
  | .addAll b => tryAdd s (b.items.foldl (fun acc x => acc + x.toNat) 0)
  | .reset => ({ s with total := 0 }, .ok 0)

def Invariant (s : State) : Prop := s.total ≤ s.limit

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  cases h; simp [Invariant]

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  cases op with
  | add n => simp only [step, tryAdd]; split <;> simp_all [Invariant]
  | addAll b => simp only [step, tryAdd]; split <;> simp_all [Invariant]
  | reset => simp [step, Invariant]

def spec : Styx.StateMachineSpec Config State Op (Except Overflow UInt16) UInt16 Unit where
  init      := init
  step      := step
  observe   := fun s => UInt16.ofNat s.total
  Invariant := Invariant
  inv_init  := inv_init
  inv_step  := inv_step
  init_ok   := ⟨{ limit := 1 }, _, rfl⟩

end Tally

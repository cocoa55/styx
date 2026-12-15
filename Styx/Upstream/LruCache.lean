module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Styx.Upstream.LruCache

structure Config where
  maxSize : UInt8
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Op where
  | put (key : UInt8) (value : Int64)
  | get (key : UInt8)
  | contains (key : UInt8)
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Reply where
  | stored
  | value (v : Option Int64)
  | present (b : Bool)
  deriving Repr, BEq, DecidableEq, WireCodec

structure Observable where
  size : UInt64
  deriving Repr, BEq, DecidableEq, WireCodec

structure State where
  maxSize : Nat
  entries : List (UInt8 × Int64)
  deriving Repr, BEq, Hashable

def init (c : Config) : Except Unit State :=
  .ok { maxSize := c.maxSize.toNat, entries := [] }

def touch (s : State) (k : UInt8) (v : Int64) : State :=
  { s with entries := ((k, v) :: s.entries.filter (·.1 != k)).take s.maxSize }

def step (s : State) (op : Op) : State × Reply :=
  match op with
  | .put k v => (touch s k v, .stored)
  | .get k =>
    match s.entries.find? (·.1 == k) with
    | none => (s, .value none)
    | some (_, v) => (touch s k v, .value (some v))
  | .contains k => (s, .present (s.entries.any (·.1 == k)))

def observe (s : State) : Observable :=
  { size := s.entries.length.toUInt64 }

def Invariant (s : State) : Prop :=
  s.entries.length ≤ s.maxSize

theorem touch_inv (s : State) (k : UInt8) (v : Int64) : Invariant (touch s k v) := by
  simpa [Invariant, touch] using Nat.min_le_left _ _

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  simp only [init, Except.ok.injEq] at h
  subst h
  simp [Invariant]

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  cases op with
  | put k v => exact touch_inv s k v
  | get k =>
    simp only [step]
    split
    · exact h
    · exact touch_inv _ _ _
  | contains k => exact h

theorem init_ok : ∃ c s, init c = .ok s :=
  ⟨{ maxSize := 1 }, _, rfl⟩

def spec : StateMachineSpec Config State Op Reply Observable Unit where
  init      := init
  step      := step
  observe   := observe
  Invariant := Invariant
  inv_init  := inv_init
  inv_step  := inv_step
  init_ok   := init_ok

end Styx.Upstream.LruCache

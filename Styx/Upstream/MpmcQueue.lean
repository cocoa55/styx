module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Styx.Upstream.MpmcQueue

structure Config where
  capacity : UInt16
  deriving Repr, BEq, DecidableEq, WireCodec

attribute [cpp_range(1, 16)] Config.capacity

inductive Op where
  | tryPush (value : Int64)
  | tryEmplace (value : Int64)
  | tryPop
  | tryConsume
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Reply where
  | accepted (ok : Bool)
  | item (value : Option Int64)
  deriving Repr, BEq, DecidableEq, WireCodec

structure Observable where
  size  : UInt64
  empty : Bool
  deriving Repr, BEq, DecidableEq, WireCodec

structure State where
  capacity : Nat
  items    : List Int64
  deriving Repr, BEq, Hashable

def init (c : Config) : Except Unit State :=
  .ok { capacity := max c.capacity.toNat 1, items := [] }

def step (s : State) (op : Op) : State × Reply :=
  match op with
  | .tryPush v | .tryEmplace v =>
    if s.items.length < s.capacity then ({ s with items := s.items ++ [v] }, .accepted true)
    else (s, .accepted false)
  | .tryPop | .tryConsume =>
    ({ s with items := s.items.tail }, .item s.items.head?)

def observe (s : State) : Observable :=
  { size := s.items.length.toUInt64, empty := s.items.isEmpty }

def Invariant (s : State) : Prop :=
  0 < s.capacity ∧ s.items.length ≤ s.capacity

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  simp only [init, Except.ok.injEq] at h
  subst h
  simp only [Invariant, List.length_nil]
  omega

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  obtain ⟨hpos, hlen⟩ := h
  have htail : s.items.tail.length ≤ s.capacity := by simp; omega
  cases op <;> simp only [step]
  · split
    · exact ⟨hpos, by simp; omega⟩
    · exact ⟨hpos, hlen⟩
  · split
    · exact ⟨hpos, by simp; omega⟩
    · exact ⟨hpos, hlen⟩
  · exact ⟨hpos, htail⟩
  · exact ⟨hpos, htail⟩

theorem init_ok : ∃ c s, init c = .ok s :=
  ⟨{ capacity := 1 }, _, rfl⟩

def spec : StateMachineSpec Config State Op Reply Observable Unit where
  init      := init
  step      := step
  observe   := observe
  Invariant := Invariant
  inv_init  := inv_init
  inv_step  := inv_step
  init_ok   := init_ok

end Styx.Upstream.MpmcQueue

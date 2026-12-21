module

public import Styx.Spec
meta import Styx.Deriving

@[expose] public section

namespace Styx.Upstream.ReaderWriterQueue

structure Config where
  initialCapacity : UInt16
  deriving Repr, BEq, DecidableEq, WireCodec

attribute [cpp_range(1, 16)] Config.initialCapacity

inductive Op where
  | enqueue (value : Int64)
  | emplace (value : Int64)
  | tryDequeue
  | peek
  | pop
  deriving Repr, BEq, DecidableEq, WireCodec

inductive Reply where
  | accepted (ok : Bool)
  | item (value : Option Int64)
  deriving Repr, BEq, DecidableEq, WireCodec

structure Observable where
  size : UInt64
  deriving Repr, BEq, DecidableEq, WireCodec

structure State where
  initialCapacity : Nat
  items           : List Int64
  deriving Repr, BEq, Hashable

def init (c : Config) : Except Unit State :=
  .ok { initialCapacity := max c.initialCapacity.toNat 1, items := [] }

def step (s : State) (op : Op) : State × Reply :=
  match op with
  | .enqueue v | .emplace v => ({ s with items := s.items ++ [v] }, .accepted true)
  | .tryDequeue => ({ s with items := s.items.tail }, .item s.items.head?)
  | .peek => (s, .item s.items.head?)
  | .pop => ({ s with items := s.items.tail }, .accepted !s.items.isEmpty)

def observe (s : State) : Observable :=
  { size := s.items.length.toUInt64 }

def Invariant (s : State) : Prop :=
  0 < s.initialCapacity

theorem inv_init (c : Config) (s : State) (h : init c = .ok s) : Invariant s := by
  simp only [init, Except.ok.injEq] at h
  subst h
  simp only [Invariant]
  omega

theorem inv_step (s : State) (op : Op) (h : Invariant s) : Invariant (step s op).1 := by
  cases op <;> exact h

theorem init_ok : ∃ c s, init c = .ok s :=
  ⟨{ initialCapacity := 1 }, _, rfl⟩

def spec : StateMachineSpec Config State Op Reply Observable Unit where
  init      := init
  step      := step
  observe   := observe
  Invariant := Invariant
  inv_init  := inv_init
  inv_step  := inv_step
  init_ok   := init_ok

end Styx.Upstream.ReaderWriterQueue

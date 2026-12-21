module

public import QueueBase

@[expose] public section

namespace EqOnlyQueue

open Styx

structure State where
  capacity : Nat
  items    : List Int64
  deriving BEq

def spec : StateMachineSpec QueueBase.Config State QueueBase.Op QueueBase.Reply QueueBase.Observable Unit :=
  QueueBase.mkSpec
    (fun c => { capacity := c.capacity, items := c.items })
    (fun s => { capacity := s.capacity, items := s.items })
    (fun _ => rfl)

end EqOnlyQueue

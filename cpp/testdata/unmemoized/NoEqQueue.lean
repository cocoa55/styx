module

public import QueueBase

@[expose] public section

namespace NoEqQueue

open Styx

structure State where
  core : QueueBase.Core

def spec : StateMachineSpec QueueBase.Config State QueueBase.Op QueueBase.Reply QueueBase.Observable Unit :=
  QueueBase.mkSpec (fun core => { core }) (·.core) (fun _ => rfl)

end NoEqQueue

module

public import Styx.Parser
meta import Styx.Deriving
meta import Styx.Parser

@[expose] public section

namespace @Name@

open Styx Styx.Parser

def dict : List String := ["\r\n", ":", ";"]

structure Msg where
  body : List UInt8
  deriving Repr, BEq, WireCodec

attribute [cpp_range(0, 16)] Msg.body

inductive Op where
  | parse (msg : Msg) (edits : List Edit) (cuts : UInt32)
  deriving Repr, BEq, WireCodec

cpp_range Op.parse edits (0, 3)

def render (m : Msg) : List UInt8 := m.body

def input : Op → List UInt8
  | .parse m edits _ => mutate dict (render m) edits

instance : SpecInput Op := ⟨input⟩

def decode (s : List UInt8) : Outcome := .ok s []

#guard decode (bytes "abc") == .ok (bytes "abc") []

def spec := Parser.spec input { strict := decode }

end @Name@

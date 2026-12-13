import Styx
import Styx.Deriving

namespace StyxTest.Deriving

open Styx Styx.WireCodec

inductive Color where
  | red
  | green
  | blue
  deriving BEq, WireCodec

structure Point where
  x : Int32
  y : Int32
  deriving BEq, WireCodec

structure Unit0 where
  deriving BEq, WireCodec

inductive Shape where
  | dot (p : Point)
  | segment (a b : Point) (c : Color)
  | tagged (label : Option UInt16) (ok : Option Bool)
  | none
  deriving BEq, WireCodec

example (s : Shape) (rest : List UInt8) : decode (encode s ++ rest) = .ok (s, rest) :=
  Shape.wire_roundtrip s rest

#guard encode Color.blue == [2]
#guard encode ({ x := 1, y := -1 } : Point) == [1, 0, 0, 0, 0xff, 0xff, 0xff, 0xff]
#guard encode ({} : Unit0) == []
#guard encode (Shape.segment ⟨1, 2⟩ ⟨3, 4⟩ .green) ==
  [1, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 1]
#guard encode (Shape.tagged (some 0x0102) (some false)) == [2, 1, 0x02, 0x01, 1, 0]
#guard encode Shape.none == [3]
#guard (decodeAll (α := Shape) [2, 0, 1, 1]).toOption == some (.tagged none (some true))
#guard (decodeAll (α := Shape) [4]).toBool == false
#guard (decodeAll (α := Color) [3]).toBool == false
#guard (decodeAll (α := Point) [1, 0, 0, 0, 0xff, 0xff, 0xff]).toBool == false

structure Doc where
  title : String
  tags : List Color
  blob : ByteArray
  pts : Array Point
  deriving WireCodec

inductive Edit where
  | rename (to : String)
  | append (shapes : List Shape)
  deriving BEq, WireCodec

example (d : Doc) (rest : List UInt8) : decode (encode d ++ rest) = .ok (d, rest) :=
  Doc.wire_roundtrip d rest

#guard encode ({ title := "é", tags := [.red, .blue], blob := ByteArray.mk #[7], pts := #[⟨1, 2⟩] } : Doc) ==
  [2, 0, 0, 0, 0xc3, 0xa9, 2, 0, 0, 0, 0, 2, 1, 0, 0, 0, 7, 1, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0]
#guard (decodeAll (α := Edit) (encode (Edit.append [.none, .dot ⟨5, 6⟩]))).toOption == some (.append [.none, .dot ⟨5, 6⟩])
#guard (decodeAll (α := Edit) [0, 1, 0, 0, 0, 0xff]).toBool == false

inductive Tree where
  | leaf
  | node (l r : Tree)

/-- error: deriving WireCodec: `StyxTest.Deriving.Tree` must not be recursive -/
#guard_msgs in deriving instance WireCodec for Tree

structure Box (α : Type) where
  val : α

/-- error: deriving WireCodec: `StyxTest.Deriving.Box` must have no parameters or indices -/
#guard_msgs in deriving instance WireCodec for Box

structure Unsupported where
  n : Nat

/-- error: deriving WireCodec: field type `Nat` of `StyxTest.Deriving.Unsupported.mk` has no WireCodec instance -/
#guard_msgs in deriving instance WireCodec for Unsupported

end StyxTest.Deriving

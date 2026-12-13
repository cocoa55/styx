import Styx

namespace StyxTest.WireCodec

open Styx Styx.RingBuffer

def roundTrips {α : Type} [WireCodec α] [BEq α] (x : α) : Bool :=
  match WireCodec.decodeAll (α := α) (WireCodec.encode x) with
  | .ok y => y == x
  | .error _ => false

def rejects {α : Type} [WireCodec α] (bytes : List UInt8) : Bool :=
  match WireCodec.decodeAll (α := α) (ByteArray.mk bytes.toArray) with
  | .ok _ => false
  | .error _ => true

#guard roundTrips (0 : UInt64) && roundTrips (UInt64.ofNat (2 ^ 64 - 1)) && roundTrips (0x0123456789abcdef : UInt64)
#guard roundTrips (-1 : Int64) && roundTrips (Int64.ofInt (-(2 ^ 63))) && roundTrips (Int64.ofInt (2 ^ 63 - 1))
#guard roundTrips true && roundTrips false && roundTrips (255 : UInt8)
#guard (WireCodec.encode (0x0123456789abcdef : UInt64)).toList == [0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01]
#guard (WireCodec.encode (-2 : Int64)).toList == [0xfe, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff]

#guard roundTrips (Op.push (-7)) && roundTrips Op.pop && roundTrips Op.clear
#guard roundTrips RingBufferError.full && roundTrips RingBufferError.empty
#guard roundTrips InitError.zeroCapacity
#guard roundTrips ({ capacity := 3 } : Config)
#guard roundTrips ({ size := 1, capacity := 4 } : Observable)
#guard roundTrips (some (5 : UInt64)) && roundTrips (none : Option UInt64)

#guard (WireCodec.encode (Except.ok (9 : Int64) : Except RingBufferError Int64)).toList == [0, 9, 0, 0, 0, 0, 0, 0, 0]
#guard (WireCodec.encode (Except.error .empty : Except RingBufferError Int64)).toList == [1, 1]

#guard rejects (α := Bool) [2]
#guard rejects (α := Bool) [1, 0]
#guard rejects (α := UInt64) [1, 2, 3, 4, 5, 6, 7]
#guard rejects (α := Op) [0, 1, 2, 3]
#guard rejects (α := Op) [3]
#guard rejects (α := Op) []
#guard rejects (α := RingBufferError) [2]
#guard rejects (α := InitError) [1]
#guard rejects (α := Option UInt8) [2, 0]
#guard rejects (α := Except InitError UInt8) [2]

end StyxTest.WireCodec

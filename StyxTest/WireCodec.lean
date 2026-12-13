import Styx

namespace StyxTest.WireCodec

open Styx Styx.WireCodec Styx.RingBuffer

def roundTrips {α : Type} [WireCodec α] [BEq α] (x : α) : Bool :=
  match decodeBytes (α := α) (encodeBytes x) with
  | .ok y => y == x
  | .error _ => false

def rejects {α : Type} [WireCodec α] (bytes : List UInt8) : Bool :=
  match decodeAll (α := α) bytes with
  | .ok _ => false
  | .error _ => true

example (x : Op) : decodeBytes (encodeBytes x) = .ok x := decodeBytes_encodeBytes x
example (x : Except RingBufferError Int64) (rest : List UInt8) :
    decode (encode x ++ rest) = .ok (x, rest) := roundtrip x rest

#guard roundTrips (0 : UInt64) && roundTrips (UInt64.ofNat (2 ^ 64 - 1)) && roundTrips (0x0123456789abcdef : UInt64)
#guard roundTrips (-1 : Int64) && roundTrips (Int64.ofInt (-(2 ^ 63))) && roundTrips (Int64.ofInt (2 ^ 63 - 1))
#guard roundTrips (-128 : Int8) && roundTrips (-1 : Int16) && roundTrips (0x7fffffff : Int32)
#guard roundTrips true && roundTrips false && roundTrips (255 : UInt8) && roundTrips (0xbeef : UInt16) && roundTrips (0xdeadbeef : UInt32)
#guard encode (0x0123456789abcdef : UInt64) == [0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01]
#guard encode (-2 : Int64) == [0xfe, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff]
#guard encode (0x0102 : UInt16) == [0x02, 0x01]

#guard roundTrips (Op.push (-7)) && roundTrips Op.pop && roundTrips Op.clear
#guard roundTrips RingBufferError.full && roundTrips RingBufferError.empty
#guard roundTrips InitError.zeroCapacity
#guard roundTrips ({ capacity := 3 } : Config)
#guard roundTrips ({ size := 1, capacity := 4 } : Observable)
#guard roundTrips (some (5 : UInt64)) && roundTrips (none : Option UInt64)

#guard encode (Op.push 1) == [0, 1, 0, 0, 0, 0, 0, 0, 0]
#guard encode Op.pop == [1] && encode Op.clear == [2]
#guard encode RingBufferError.full == [0] && encode RingBufferError.empty == [1]
#guard encode ({ capacity := 2 } : Config) == [2, 0, 0, 0, 0, 0, 0, 0]
#guard encode ({ size := 1, capacity := 2 } : Observable) == [1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0]
#guard encode (Except.ok (9 : Int64) : Except RingBufferError Int64) == [0, 9, 0, 0, 0, 0, 0, 0, 0]
#guard encode (Except.error .empty : Except RingBufferError Int64) == [1, 1]

#guard rejects (α := Bool) [2]
#guard rejects (α := Bool) [1, 0]
#guard rejects (α := UInt64) [1, 2, 3, 4, 5, 6, 7]
#guard rejects (α := Op) [0, 1, 2, 3]
#guard rejects (α := Op) [3]
#guard rejects (α := Op) []
#guard rejects (α := RingBufferError) [2]
#guard rejects (α := InitError) [1]
#guard rejects (α := Config) [1, 0, 0, 0, 0, 0, 0, 0, 0]
#guard rejects (α := Option UInt8) [2, 0]
#guard rejects (α := Except InitError UInt8) [2]

example (xs : List (Option Int16)) (rest : List UInt8) : decode (encode xs ++ rest) = .ok (xs, rest) := roundtrip xs rest
example (s : String) : decodeBytes (encodeBytes s) = .ok s := decodeBytes_encodeBytes s

#guard roundTrips ([] : List UInt8) && roundTrips [1, 2, (3 : UInt16)] && roundTrips [[true], [], [false, true]]
#guard roundTrips #[some (-1 : Int8), none] && roundTrips (ByteArray.mk #[0, 255, 7]) && roundTrips ByteArray.empty
#guard roundTrips "" && roundTrips "héllo €𝄞" && roundTrips [Op.push 1, Op.pop]
#guard encode ([] : List UInt64) == [0, 0, 0, 0]
#guard encode [1, (2 : UInt16)] == [2, 0, 0, 0, 1, 0, 2, 0]
#guard encode (ByteArray.mk #[9, 8]) == [2, 0, 0, 0, 9, 8]
#guard encode "hé" == [3, 0, 0, 0, 0x68, 0xc3, 0xa9]
#guard encode "hé" == encode [(0x68 : UInt8), 0xc3, 0xa9]

#guard rejects (α := List UInt8) [1, 0, 0]
#guard rejects (α := List UInt16) [1, 0, 0, 0, 7]
#guard rejects (α := List Bool) [1, 0, 0, 0, 2]
#guard rejects (α := String) [1, 0, 0, 0, 0x80]
#guard rejects (α := String) [2, 0, 0, 0, 0xc0, 0x80]
#guard rejects (α := String) [3, 0, 0, 0, 0xed, 0xa0, 0x80]
#guard rejects (α := String) [4, 0, 0, 0, 0xf4, 0x90, 0x80, 0x80]
#guard rejects (α := ByteArray) [0xff, 0xff, 0xff, 0xff]

end StyxTest.WireCodec

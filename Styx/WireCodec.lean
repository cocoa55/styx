namespace Styx

/-- Little-endian binary wire codec for crossing the Styx C ABI boundary. -/
class WireCodec (α : Type) where
  encode : α → ByteArray
  decode : ByteArray → Nat → Except String (α × Nat)

def WireCodec.decodeAll {α : Type} [WireCodec α] (buf : ByteArray) : Except String α := do
  let (val, next) ← WireCodec.decode buf 0
  if next == buf.size then
    .ok val
  else
    .error s!"trailing bytes: consumed {next} of {buf.size}"

private def readUInt8 (buf : ByteArray) (pos : Nat) : Except String (UInt8 × Nat) :=
  if h : pos < buf.size then
    .ok (buf.get pos h, pos + 1)
  else
    .error "unexpected EOF reading UInt8"

instance : WireCodec Unit where
  encode _ := ByteArray.empty
  decode _ pos := .ok ((), pos)

instance : WireCodec Bool where
  encode b := ByteArray.mk #[if b then 1 else 0]
  decode buf pos := do
    let (b, next) ← readUInt8 buf pos
    match b with
    | 0 => .ok (false, next)
    | 1 => .ok (true, next)
    | _ => .error s!"invalid Bool tag: {b}"

instance : WireCodec UInt8 where
  encode b := ByteArray.mk #[b]
  decode := readUInt8

instance : WireCodec UInt64 where
  encode v :=
    ByteArray.mk #[
      (v &&& 0xff).toUInt8,
      ((v >>> 8) &&& 0xff).toUInt8,
      ((v >>> 16) &&& 0xff).toUInt8,
      ((v >>> 24) &&& 0xff).toUInt8,
      ((v >>> 32) &&& 0xff).toUInt8,
      ((v >>> 40) &&& 0xff).toUInt8,
      ((v >>> 48) &&& 0xff).toUInt8,
      ((v >>> 56) &&& 0xff).toUInt8
    ]
  decode buf pos :=
    if pos + 8 ≤ buf.size then
      let b0 := (buf.get! pos).toUInt64
      let b1 := (buf.get! (pos + 1)).toUInt64 <<< 8
      let b2 := (buf.get! (pos + 2)).toUInt64 <<< 16
      let b3 := (buf.get! (pos + 3)).toUInt64 <<< 24
      let b4 := (buf.get! (pos + 4)).toUInt64 <<< 32
      let b5 := (buf.get! (pos + 5)).toUInt64 <<< 40
      let b6 := (buf.get! (pos + 6)).toUInt64 <<< 48
      let b7 := (buf.get! (pos + 7)).toUInt64 <<< 56
      .ok (b0 ||| b1 ||| b2 ||| b3 ||| b4 ||| b5 ||| b6 ||| b7, pos + 8)
    else
      .error "unexpected EOF reading UInt64"

instance : WireCodec Int64 where
  encode v := WireCodec.encode v.toUInt64
  decode buf pos := do
    let (u, next) ← WireCodec.decode (α := UInt64) buf pos
    .ok (Int64.ofUInt64 u, next)

instance {α : Type} [WireCodec α] : WireCodec (Option α) where
  encode
    | none   => ByteArray.mk #[0]
    | some x => ByteArray.mk #[1] ++ WireCodec.encode x
  decode buf pos := do
    let (tag, p1) ← readUInt8 buf pos
    match tag with
    | 0 => .ok (none, p1)
    | 1 =>
      let (x, p2) ← WireCodec.decode (α := α) buf p1
      .ok (some x, p2)
    | _ => .error s!"invalid Option tag: {tag}"

instance {ε α : Type} [WireCodec ε] [WireCodec α] : WireCodec (Except ε α) where
  encode
    | .ok x    => ByteArray.mk #[0] ++ WireCodec.encode x
    | .error e => ByteArray.mk #[1] ++ WireCodec.encode e
  decode buf pos := do
    let (tag, p1) ← readUInt8 buf pos
    match tag with
    | 0 =>
      let (x, p2) ← WireCodec.decode (α := α) buf p1
      .ok (.ok x, p2)
    | 1 =>
      let (e, p2) ← WireCodec.decode (α := ε) buf p1
      .ok (.error e, p2)
    | _ => .error s!"invalid Except tag: {tag}"

end Styx

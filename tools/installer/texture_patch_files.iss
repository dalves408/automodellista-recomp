{ Written by tools/installer/build_texture_pack.py; do not edit by hand. The files the texture update replaces
  or adds, with their new sizes; -1 for any other file. }
function TexturePatchFileBytes(Relative: String): Int64;
begin
  Result := -1;
  Relative := Lowercase(Relative);
  if Relative = '0e66aa2e06ca14a7_256x256_f0b.dds' then Result := 5592580
  else if Relative = '15af5ca4de9c41a5_256x256_f0b.dds' then Result := 5592580
  else if Relative = '16c657d3014f68c2_256x256_f0b.dds' then Result := 5592580
  else if Relative = '36b221e439877ddc_256x256_f0b.dds' then Result := 5592580
  else if Relative = '3954db096c86f0fd_128x128_f0b.dds' then Result := 1398276
  else if Relative = '45f18292d049f8f0_256x256_f0b.dds' then Result := 5592580
  else if Relative = '4894aed468cfde6f_256x256_f0b.dds' then Result := 5592580
  else if Relative = '49bfbb422a1298ae_256x256_f0b.dds' then Result := 5592580
  else if Relative = '5ada9df2bb74b870_256x256_f0b.dds' then Result := 5592580
  else if Relative = '7ede7b6a2fed1bcd_256x256_f0b.dds' then Result := 5592580
  else if Relative = '8e0a7bf404f71616_256x256_f0b.dds' then Result := 5592580
  else if Relative = '97a268315176bc61_256x256_f0b.dds' then Result := 5592580
  else if Relative = 'a2c65e1e857be8d2_256x256_f0b.dds' then Result := 5592580
  else if Relative = 'c078cb2ed9ab6f67_256x256_f0b.dds' then Result := 5592580
  else if Relative = 'c46fa1050ba0b8f9_256x256_f0b.dds' then Result := 5592580
  else if Relative = 'c52dfb8850dec9d4_256x256_f0b.dds' then Result := 5592580
  else if Relative = 'd2c7d87afa41e821_256x256_f0b.dds' then Result := 5592580
  else if Relative = 'de66caad24d8f860_256x256_f0b.dds' then Result := 5592580
  else if Relative = 'f32f36296f554d30_256x256_f0b.dds' then Result := 5592580;
end;

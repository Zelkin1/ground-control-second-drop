# game_object.h

These helpers read and write fields of game objects, given the field's byte offset from the object start. Fields wider than a byte are copied with `memcpy`, because a pointer cast would be undefined behavior for a field that is not aligned to its type, and would break strict aliasing. A field whose type is fixed has a `gc::Field_` constant instead of an `int` offset, so that the pointer and address readers return typed pointers and the casts stay in the gc_*.h headers. `gc::readGlobal` reads gc.exe globals by address in the same way. The game methods take the MSVC `__thiscall` calling convention, which the hooks and function types of the gc_*.h headers write out: the object pointer goes in `ECX`, and the callee pops the stack arguments; clang's default `cdecl` would pass the object on the stack.

- `gc::readFloat` returns the float at byte `offset` in `object`.

- `gc::writeFloat` stores `value` at byte `offset` in `object`.

- `gc::readPointer` returns the pointer at byte `offset` in `object`. The cast silences the lint check bugprone-multi-level-implicit-pointer-conversion.

- `gc::writePointer` stores `pointer` at byte `offset` in `object`. The cast silences the lint check bugprone-multi-level-implicit-pointer-conversion.

- `gc::readByte` returns the byte at `offset` in `object`, as an `int` from 0 to 255.

- `gc::writeByte` stores the low byte of `value` at byte `offset` in `object`.

- `gc::readU16` returns the unsigned 16-bit integer at byte `offset` in `object`, as an `int`.

- `gc::readI16` returns the signed 16-bit integer at byte `offset` in `object`, as an `int`.

- `gc::readU32` returns the unsigned 32-bit integer at byte `offset` in `object`.

- `gc::readInt` returns the `int` at byte `offset` in `object`.

- `gc::writeInt` stores `value` at byte `offset` in `object`.

- `gc::readDouble` returns the double at byte `offset` in `object`.

- `gc::getFieldAddress` returns the address of the field at byte `offset` in `object`, for a field passed by pointer or an embedded object. The result is not `const`, even for a `const` `object`.

- `Field_`: byte offset of a game object field of type `T`, or of entry type `T` for an array field.
- `Field_::offset`: bytes from the object start

- `gc::readPointer` returns the pointer stored in the pointer field `Field` of `object`, typed as the field.

- `gc::writePointer` stores `pointer` in the pointer field `Field` of `object`.

- `gc::getFieldAddress` returns the address of `Field` in `object`, as a pointer to the type of the field. The result is not `const`, unless `T` is.

- `gc::hasVtable` tells whether the first field of `object`, its vtable pointer, is the gc.exe vtable at `vtableAddress`, which identifies the class of the object.

- `gc::readMethod` returns the function in vtable `slot` of the C++ object `object`. The vtable pointer is the first field of the object.

- `gc::getPointerArray` returns the array of pointers embedded at byte `offset` in `object`. The caller knows the array length from the object layout.

- `gc::readGlobal` returns the value of type `T` stored at the gc.exe data address `address`. It copies the value with `memcpy`, which also reads a global that is not aligned to its type. The cast and `sizeof(T)` silence the lint checks of pointer copies when `T` is a pointer type.

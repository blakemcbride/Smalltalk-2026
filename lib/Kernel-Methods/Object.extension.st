Extension { #name : 'Object' }

{ #category : '*Kernel-Methods-Fixes' }
Object >> tryPrimitive5: arg1 with: arg2 with: arg3 with: arg4 with: arg5 [
	"Not a real primitive: the template ContextPart>>doPrimitive:receiver:
	 args: runs a primitive of five arguments through, as 1983's
	 tryPrimitive0 to tryPrimitive4:with:with:with: are for none to four.
	 1983's longest primitive took four; this system's compiler,
	 primitive 228, takes five, and the simulator refused it (Bugs10
	 INTERP-1; see ContextPart class>>initPrimitives)."
	<primitive: 7>
	^#primitiveFail
]

{ #category : '*Kernel-Methods-Fixes' }
Object >> tryPrimitive6: arg1 with: arg2 with: arg3 with: arg4 with: arg5 with: arg6 [
	"The template for a primitive of six arguments: 228, the compiler, in
	 its Blue Book form.  See tryPrimitive5:with:with:with:with:."
	<primitive: 7>
	^#primitiveFail
]

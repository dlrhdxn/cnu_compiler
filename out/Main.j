.version 49 0
.class public Main
.super java/lang/Object

.method public static main : ()V
.limit stack 1
.limit locals 1
	iconst_0
	invokestatic Main/hello (I)I
	istore_0
	iload_0
	invokestatic Main/show (I)V
	return
.end method

.method public static hello : (I)I
.limit stack 2
.limit locals 6
	iload_0
	istore_1
	iconst_3
	istore_2
L1:
	iload_2
	iconst_0
	if_icmpgt LJ1
	iconst_0
	goto LJ2
LJ1:
	iconst_1
LJ2:
	istore_3
	iload_3
	ifeq L2
	iload_1
	iconst_1
	iadd
	istore 4
	iload 4
	istore_1
	iload_2
	iconst_1
	isub
	istore_2
	iload 4
	iconst_2
	if_icmpeq LJ3
	iconst_0
	goto LJ4
LJ3:
	iconst_1
LJ4:
	istore 5
	iload 5
	ifeq L1
	iload 4
	iconst_1
	iadd
	istore_1
	goto L1
L2:
	iload_1
	ireturn
.end method

.method public static show : (I)V
.limit stack 2
.limit locals 1
	getstatic java/lang/System/out Ljava/io/PrintStream;
	iload_0
	invokevirtual java/io/PrintStream/println (I)V
	return
.end method

.method public static main : ([Ljava/lang/String;)V
.limit stack 0
.limit locals 1
	invokestatic Main/main ()V
	return
.end method
.end class

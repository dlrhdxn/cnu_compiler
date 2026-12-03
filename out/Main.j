.version 49 0
.class public Main
.super java/lang/Object

.method public static main : ()V
.limit stack 2
.limit locals 2
iconst_0
istore 1
iload 1
invokestatic Main/hello (I)I
istore 0
iload 0
istore 1
iload 1
invokestatic Main/show (I)V
return
.end method

.method public static hello : (I)I
.limit stack 2
.limit locals 5
iconst_3
istore 1
L1:
iload 1
iconst_0
if_icmpgt LJACMP1
iconst_0
goto LJACMP2
LJACMP1:
iconst_1
LJACMP2:
istore 2
iload 2
ifeq L2
iload 0
iconst_1
iadd
istore 3
iload 3
istore 0
iload 1
iconst_1
isub
istore 4
iload 4
istore 1
goto L1
L2:
iload 0
ireturn
.end method

.method public static show : (I)V
.limit stack 2
.limit locals 1
getstatic java/lang/System/out Ljava/io/PrintStream;
iload 0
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

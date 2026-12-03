func main()
	param 0
	t1 = call hello, 1
	param t1
	call show, 1
endfunc
func hello(x_0)
	b_1 = 3
L1:
	t1 = b_1 > 0
	ifFalse t1 goto L2
	t2 = x_0 + 1
	x_0 = t2
	t3 = b_1 - 1
	b_1 = t3
	goto L1
L2:
	return x_0
endfunc
func show(x_0)
	print_i32 x_0
endfunc

func main()
	a_0 = 0
	param a_0
	t1 = call hello, 1
	a_0 = t1
	param a_0
	call show, 1
endfunc
func hello(x_0)
	i_1 = x_0
	b_2 = 3
L1:
	t1 = b_2 > 0
	ifFalse t1 goto L2
	ifFalse 1 goto L3
	t2 = i_1 + 1
	i_1 = t2
L3:
	t3 = b_2 - 1
	b_2 = t3
	t4 = i_1 == 2
	ifFalse t4 goto L4
	t5 = i_1 + 1
	i_1 = t5
L4:
	goto L1
L2:
	return i_1
endfunc
func show(x_0)
	print_i32 x_0
endfunc

func main()
	param 0
	t1 = call hello, 1
	param t1
	call show, 1
endfunc
func hello(x_0)
	i_1 = x_0
	b_2 = 3
L1:
	t1 = b_2 > 0
	ifFalse t1 goto L2
	t2 = i_1 + 1
	i_1 = t2
	b_2 = b_2 - 1
	t4 = t2 == 2
	ifFalse t4 goto L1
	i_1 = t2 + 1
	goto L1
L2:
	return i_1
endfunc
func show(x_0)
	print_i32 x_0
endfunc

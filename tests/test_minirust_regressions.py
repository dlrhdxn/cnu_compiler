import json
import pathlib
import subprocess
import tempfile
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCES = {
    "lexer": ROOT / "src/lexer.c++",
    "parser": ROOT / "src/RDP.c++",
    "tacgen": ROOT / "src/tacgen.c++",
    "optimizer": ROOT / "src/optimizer.c++",
    "jagen": ROOT / "src/JAgen.c++",
}


class MinirustRegressionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build_dir = tempfile.TemporaryDirectory(prefix="minirust-build-")
        cls.binaries = {}
        for name, source in SOURCES.items():
            binary = pathlib.Path(cls.build_dir.name) / name
            subprocess.run(
                ["g++", "-std=c++17", str(source), "-o", str(binary)],
                check=True,
                cwd=ROOT,
            )
            cls.binaries[name] = binary

    @classmethod
    def tearDownClass(cls):
        cls.build_dir.cleanup()

    def compile_source(self, source, execute=False):
        with tempfile.TemporaryDirectory(prefix="minirust-case-") as directory:
            work = pathlib.Path(directory)
            source_path = work / "input.mrs"
            source_path.write_text(source)
            log_path = work / "compiler.log"
            tokens_path = work / "tokens.txt"
            ast_path = work / "ast.json"
            raw_tac_path = work / "program.raw.tac"
            tac_path = work / "program.tac"
            optimization_log_path = work / "program.optimizer.log"
            cfg_path = work / "program.cfg.dot"
            assembly_path = work / "Main.j"
            stages = [
                ("lexer", [str(source_path), str(log_path), str(tokens_path)]),
                ("parser", [str(tokens_path), str(log_path), str(ast_path)]),
                (
                    "tacgen",
                    [
                        str(ast_path),
                        str(log_path),
                        str(raw_tac_path),
                    ],
                ),
                (
                    "optimizer",
                    [
                        str(raw_tac_path),
                        str(tac_path),
                        "--log",
                        str(optimization_log_path),
                        "--cfg",
                        str(cfg_path),
                    ],
                ),
                (
                    "jagen",
                    [
                        str(ast_path),
                        str(tac_path),
                        str(log_path),
                        str(assembly_path),
                    ],
                ),
            ]
            ast_before_tacgen = None
            for name, arguments in stages:
                result = subprocess.run(
                    [str(self.binaries[name]), *arguments],
                    text=True,
                    capture_output=True,
                )
                if result.returncode:
                    return {
                        "failed_stage": name,
                        "stderr": result.stderr,
                        "log": log_path.read_text() if log_path.exists() else "",
                        "tac": tac_path.read_text() if tac_path.exists() else "",
                    }
                if name == "parser":
                    ast_before_tacgen = ast_path.read_bytes()

            outcome = {
                "failed_stage": None,
                "tac": tac_path.read_text(),
                "ast": json.loads(ast_path.read_text()),
                "ast_unchanged": ast_path.read_bytes() == ast_before_tacgen,
                "log": log_path.read_text() if log_path.exists() else "",
                "optimization_log": (
                    optimization_log_path.read_text()
                    if optimization_log_path.exists()
                    else ""
                ),
                "cfg": cfg_path.read_text() if cfg_path.exists() else "",
                "stdout": "",
            }
            if execute:
                assembled = subprocess.run(
                    [
                        "python3",
                        str(ROOT / "krakatau_v1/assemble.py"),
                        "-q",
                        "-out",
                        str(work),
                        str(assembly_path),
                    ],
                    text=True,
                    capture_output=True,
                )
                if assembled.returncode:
                    outcome["failed_stage"] = "assembler"
                    outcome["stderr"] = assembled.stderr
                    return outcome
                launched = subprocess.run(
                    ["java", "-cp", str(work), "Main"],
                    text=True,
                    capture_output=True,
                )
                if launched.returncode:
                    outcome["failed_stage"] = "java"
                    outcome["stderr"] = launched.stderr
                    return outcome
                outcome["stdout"] = launched.stdout
            return outcome

    def optimize_tac(self, tac):
        with tempfile.TemporaryDirectory(prefix="minirust-tac-") as directory:
            work = pathlib.Path(directory)
            input_path = work / "input.tac"
            output_path = work / "output.tac"
            input_path.write_text(tac)
            result = subprocess.run(
                [str(self.binaries["optimizer"]), str(input_path), str(output_path)],
                text=True,
                capture_output=True,
            )
            result.optimized_tac = (
                output_path.read_text() if output_path.exists() else ""
            )
            return result

    def run_lexer(self, source):
        with tempfile.TemporaryDirectory(prefix="minirust-lexer-") as directory:
            work = pathlib.Path(directory)
            source_path = work / "input.mrs"
            source_path.write_bytes(source)
            log_path = work / "compiler.log"
            tokens_path = work / "tokens.txt"
            result = subprocess.run(
                [
                    str(self.binaries["lexer"]),
                    str(source_path),
                    str(log_path),
                    str(tokens_path),
                ],
                capture_output=True,
            )
            tokens = tokens_path.read_text() if tokens_path.exists() else ""
            return result, tokens

    def test_lexer_rejects_identifier_suffix_on_number(self):
        result, _ = self.run_lexer(b"12ab")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b"ERROR at 2", result.stderr)

    def test_lexer_scans_long_whitespace_and_comments(self):
        result, tokens = self.run_lexer(
            b" " * 200_000 + b"//" + b"comment " * 20_000 + b"\nfn main() {}\n"
        )
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        self.assertIn("FN('fn')", tokens)
        self.assertIn("ID('main')", tokens)
        self.assertTrue(tokens.endswith("EOF('')\n"))

    def test_lexer_checks_arguments_and_handles_non_ascii_input(self):
        missing_arguments = subprocess.run(
            [str(self.binaries["lexer"])],
            capture_output=True,
        )
        self.assertNotEqual(missing_arguments.returncode, 0)
        self.assertIn(b"Usage:", missing_arguments.stderr)

        invalid_byte, _ = self.run_lexer(b"\xff")
        self.assertNotEqual(invalid_byte.returncode, 0)
        self.assertIn(b"ERROR at 0", invalid_byte.stderr)

    def test_inferred_forward_return_type_reaches_jvm_signature(self):
        result = self.compile_source(
            """\
fn caller() -> i32 { return value(); }
fn value() { return 7; }
fn main() { print(caller()); }
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        functions = {item["name"]: item for item in result["ast"]["functions"]}
        self.assertEqual(functions["value"]["returnType"], "i32")
        self.assertEqual(result["stdout"], "7\n")

    def test_inferred_return_type_is_written_to_ast_and_used_by_backend(self):
        result = self.compile_source(
            """\
fn value() {
    if true { return 7; } else { return 9; }
}
fn main() { print(value()); }
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        functions = {item["name"]: item for item in result["ast"]["functions"]}
        self.assertEqual(functions["value"]["returnType"], "i32")
        self.assertEqual(result["stdout"], "7\n")

    def test_fixed_arrays_support_indexing_copy_calls_and_repetition(self):
        result = self.compile_source(
            """\
fn echo(values: [i32; 3]) -> [i32; 3] { return values; }
fn first(values: [i32; 3]) -> i32 { return values[0]; }
fn main() {
    let mut values: [i32; 3] = [1, 2, 3];
    values[1] = 4;
    let duplicate: [i32; 3] = echo(values);
    values[0] = 9;
    print(duplicate[0]);
    print(first(values));
    print(values.len());
    let flags: [bool; 2] = [true; 2];
    print(flags[1]);
    let empty: [i32; 0] = [];
    print(empty.len());
}
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "1\n9\n3\ntrue\n0\n")

    def test_feature_fixture_matches_its_expected_output(self):
        fixture = ROOT / "tests/features/for_and_language_features.mrs"
        source = fixture.read_text()
        expected_lines = []
        reading_expected = False
        for line in source.splitlines():
            if not reading_expected:
                reading_expected = line == "// Expected output:"
            elif line.startswith("// "):
                expected_lines.append(line[3:])
            else:
                break

        self.assertTrue(expected_lines, "fixture must declare its expected output")
        result = self.compile_source(source, execute=True)
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "\n".join(expected_lines) + "\n")

    def test_nested_calls_preserve_argument_order(self):
        result = self.compile_source(
            """\
fn identity(value: i32) -> i32 { return value; }
fn add(left: i32, right: i32) -> i32 { return left + right; }
fn main() { print(add(identity(1), identity(2))); }
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "3\n")

    def test_positive_i32_overflow_is_rejected(self):
        result = self.compile_source("fn main() { print(2147483648); }\n")
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("outside the i32 range", result["stderr"])

    def test_very_large_i32_literal_is_rejected_without_overflow(self):
        result = self.compile_source("fn main() { print(99999999999); }\n")
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("outside the i32 range", result["stderr"])

    def test_i32_minimum_is_accepted_without_overflow(self):
        result = self.compile_source(
            "fn main() { print(-2147483648); }\n",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "-2147483648\n")

    def test_explicit_local_type_is_checked(self):
        result = self.compile_source(
            "fn main() { let value: i32 = true; }\n"
        )
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("TYPE_MISMATCH variable initializer", result["stderr"])

    def test_function_parameters_are_immutable(self):
        result = self.compile_source(
            "fn change(value: i32) -> i32 { value = 2; return value; }\n"
            "fn main() { print(change(1)); }\n"
        )
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("IMMUTABLE_ASSIGN", result["stderr"])

    def test_inferred_recursive_return_requires_annotation(self):
        result = self.compile_source(
            "fn recurse() { return recurse(); }\n"
            "fn main() { }\n"
        )
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("add an explicit return type", result["stderr"])

    def test_inferred_void_mutual_recursion_is_supported(self):
        result = self.compile_source(
            """\
fn left(value: i32) {
    if value > 0 { right(value - 1); }
}
fn right(value: i32) {
    if value > 0 { left(value - 1); }
}
fn main() { left(3); }
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "")

    def test_every_return_statement_is_type_checked(self):
        result = self.compile_source(
            "fn value() -> i32 { return 1; return true; }\n"
            "fn main() { print(value()); }\n"
        )
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("TYPE_MISMATCH return type", result["stderr"])

    def test_returns_inside_if_and_while_are_type_checked(self):
        programs = [
            "fn value(c: bool) -> i32 { if c { return true; } return 1; }\n"
            "fn main() { }\n",
            "fn value(c: bool) -> i32 { while c { return true; } return 1; }\n"
            "fn main() { }\n",
        ]
        for source in programs:
            with self.subTest(source=source):
                result = self.compile_source(source)
                self.assertEqual(result["failed_stage"], "parser")
                self.assertIn("TYPE_MISMATCH return type", result["stderr"])

    def test_max_id_includes_nested_block_variables(self):
        result = self.compile_source(
            """\
fn main() {
    { let b: i32 = 1; let c: i32 = 2; }
}
"""
        )
        self.assertIsNone(result["failed_stage"], result)
        main = next(fn for fn in result["ast"]["functions"] if fn["name"] == "main")
        self.assertEqual(main["maxID"], 1)

    def test_print_rejects_void_expression(self):
        result = self.compile_source(
            "fn nothing() { return; }\n"
            "fn main() { print(nothing()); }\n"
        )
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("TYPE_MISMATCH print expression", result["stderr"])

    def test_assignment_rhs_preserves_left_operand_and_ast(self):
        result = self.compile_source(
            """\
fn main() {
    let mut x: i32 = 1;
    print(x + (x = 5));
    print(x);
}
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "6\n5\n")
        self.assertTrue(result["ast_unchanged"])
        self.assertEqual(result["log"], "")

    def test_main_signature_is_checked_before_backend(self):
        result = self.compile_source(
            "fn main() -> i32 { return 1; }\n"
        )
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("main must not return a value", result["stderr"])

    def test_short_circuit_skips_side_effects_after_optimization(self):
        result = self.compile_source(
            """\
fn side_effect() -> bool { print(99); return true; }
fn check(flag: bool) -> bool { return flag && side_effect(); }
fn main() {
    print(check(false));
    print(check(true));
}
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "false\n99\ntrue\n")

    def test_optimizer_folds_expressions_and_prunes_branches(self):
        result = self.compile_source(
            """\
fn main() {
    if (2 + 3 == 5) { print(4 * 5); } else { print(99); }
    while false { print(88); }
}
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "20\n")
        self.assertNotIn("goto", result["tac"])

    def test_strength_reduces_small_constant_multipliers(self):
        result = self.compile_source(
            """\
fn scale(value: i32) -> i32 {
    return value * 2 + value * 3 + value * 5;
}
fn negativeScale(value: i32) -> i32 {
    return value * -3;
}
fn main() {
    print(scale(7));
    print(scale(2000000000));
    print(negativeScale(7));
}
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "70\n-1474836480\n-21\n")

        scale_tac = result["tac"].split("func scale(", 1)[1].split(
            "endfunc", 1
        )[0]
        negative_scale_tac = result["tac"].split("func negativeScale(", 1)[1].split(
            "endfunc", 1
        )[0]
        self.assertIn(" << 1", scale_tac)
        self.assertIn(" << 2", scale_tac)
        self.assertNotIn(" * ", scale_tac)
        self.assertIn(" << 1", negative_scale_tac)
        self.assertNotIn(" * ", negative_scale_tac)

    def test_optimizer_writes_pass_report_and_final_cfg(self):
        result = self.compile_source(
            """\
fn calculate(value: i32) -> i32 {
    if value > 0 { return value * 3; }
    return value % 5;
}
fn main() { print(calculate(2)); }
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "6\n")
        self.assertIn("Function calculate:", result["optimization_log"])
        self.assertIn("Strength reduction:", result["optimization_log"])
        self.assertIn("digraph CFG", result["cfg"])
        self.assertIn('label="calculate"', result["cfg"])
        self.assertIn('[label="true"]', result["cfg"])
        self.assertIn('[label="false"]', result["cfg"])

    def test_bitwise_shift_and_modulo_operators(self):
        result = self.compile_source(
            """\
fn main() {
    print(17 % 5);
    print(1 << 35);
    print(-8 >> 2);
    print(6 & 3);
    print(4 ^ 1);
    print(1 | 2);
    print(1 + 2 << 2);
    print(1 | 2 ^ 3 & 4 << 1);
    print(-2147483648 % -1);
    print(-2147483648 / -1);
}
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(
            result["stdout"], "2\n8\n-2\n2\n5\n3\n12\n3\n0\n-2147483648\n"
        )

    def test_modulo_by_zero_is_not_optimized_away(self):
        result = self.compile_source("fn main() { print(1 % 0); }\n")
        self.assertIsNone(result["failed_stage"], result)
        self.assertIn("% 0", result["tac"])

    def test_bitwise_operators_require_i32_operands(self):
        result = self.compile_source("fn main() { print(true & false); }\n")
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("TYPE_MISMATCH", result["stderr"])

    def test_ast_short_circuit_does_not_evaluate_discarded_rhs(self):
        result = self.compile_source(
            "fn main() { print(false && 1 / 0 == 0); }\n",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "false\n")

    def test_loop_invariant_motion_preserves_loop_result(self):
        result = self.compile_source(
            """\
fn calculate(count: i32, factor: i32) -> i32 {
    let mut index: i32 = 0;
    let mut total: i32 = 0;
    while index < count {
        total = total + factor * 7;
        index = index + 1;
    }
    return total;
}
fn main() { print(calculate(5, 3)); }
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "105\n")

    def test_break_and_continue_in_while_and_for_loops(self):
        result = self.compile_source(
            """\
fn main() {
    let mut i: i32 = 0;
    let mut total: i32 = 0;
    while i < 10 {
        i = i + 1;
        if i == 3 { continue; }
        if i == 7 { break; }
        total = total + i;
    }
    print(total);
    print(i);

    let mut forTotal: i32 = 0;
    for j in 0..10 {
        if j % 2 == 0 { continue; }
        if j == 7 { break; }
        forTotal = forTotal + j;
    }
    print(forTotal);

    let mut nestedTotal: i32 = 0;
    for outer in 0..3 {
        for inner in 0..5 {
            if inner == 2 { break; }
            nestedTotal = nestedTotal + 1;
        }
        if outer == 1 { continue; }
        nestedTotal = nestedTotal + 10;
    }
    print(nestedTotal);
}
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "18\n7\n9\n26\n")

    def test_break_and_continue_are_rejected_outside_loops(self):
        for keyword, error in (
            ("break", "BREAK_OUTSIDE_LOOP"),
            ("continue", "CONTINUE_OUTSIDE_LOOP"),
        ):
            with self.subTest(keyword=keyword):
                result = self.compile_source(f"fn main() {{ {keyword}; }}\n")
                self.assertEqual(result["failed_stage"], "parser")
                self.assertIn(error, result["stderr"])

    def test_prefix_postfix_increment_and_compound_assignments(self):
        result = self.compile_source(
            """\
fn main() {
    let mut value: i32 = 5;
    print(value++);
    print(value);
    print(++value);
    print(value--);
    print(--value);
    print(value + value++);
    value = 5;

    value += 3;
    value -= 1;
    value *= 2;
    value /= 2;
    value %= 4;
    value |= 8;
    value &= 10;
    value ^= 3;
    value <<= 1;
    value >>= 2;
    print(value);
    print(value += 1);
    print(value);
}
""",
            execute=True,
        )
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "5\n6\n7\n7\n5\n10\n4\n5\n5\n")

    def test_increment_and_compound_assignment_require_mutable_i32(self):
        programs = [
            ("fn main() { let value: i32 = 1; value++; }\n", "IMMUTABLE_ASSIGN"),
            ("fn main() { let mut value: bool = true; value += true; }\n", "TYPE_MISMATCH"),
        ]
        for source, error in programs:
            with self.subTest(source=source):
                result = self.compile_source(source)
                self.assertEqual(result["failed_stage"], "parser")
                self.assertIn(error, result["stderr"])

    def test_small_constant_trip_loop_is_fully_unrolled(self):
        result = self.optimize_tac(
            """\
func main()
index = 0
total = 0
L0:
test = index < 3
if test goto L1
goto L2
L1:
total = total + 1
index = index + 1
goto L0
L2:
print_i32 total
print_i32 index
return
endfunc
"""
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.optimized_tac.count("print_i32 3"), 2)
        self.assertNotIn("if ", result.optimized_tac)

    def test_large_constant_trip_loop_unrolls_remainder_before_groups(self):
        result = self.optimize_tac(
            """\
func main()
index = 0
total = 0
L0:
test = index < 137
if test goto L1
goto L2
L1:
total = total + 1
index = index + 1
goto L0
L2:
print_i32 total
print_i32 index
return
endfunc
"""
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("total = 1", result.optimized_tac)
        self.assertIn("index = 1", result.optimized_tac)
        self.assertIn("index = index + 4", result.optimized_tac)
        self.assertEqual(result.optimized_tac.count("total = total + 1"), 4)

    def test_pure_call_hoisting_and_factor_four_unrolling(self):
        source = (ROOT / "tests/optimization/call_licm_loop_unrolling.mrs").read_text()
        result = self.compile_source(source, execute=True)
        self.assertIsNone(result["failed_stage"], result)
        self.assertEqual(result["stdout"], "-1589934592\n")

        calculate_tac = result["tac"].split("func calculate(", 1)[1].split(
            "endfunc", 1
        )[0]
        self.assertEqual(calculate_tac.count("call add, 1"), 1)
        self.assertLess(calculate_tac.index("call add"), calculate_tac.index("L"))
        self.assertNotIn("ifFalse 1", calculate_tac)
        self.assertIn("+ 4", calculate_tac)

    def test_missing_token_file_is_reported_without_crashing(self):
        with tempfile.TemporaryDirectory(prefix="minirust-missing-") as directory:
            missing = pathlib.Path(directory) / "missing.tokens"
            result = subprocess.run(
                [
                    str(self.binaries["parser"]),
                    str(missing),
                    str(pathlib.Path(directory) / "log"),
                    str(pathlib.Path(directory) / "ast.json"),
                ],
                text=True,
                capture_output=True,
            )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("cannot open token input", result.stderr)

    def test_malformed_token_file_is_reported_without_crashing(self):
        with tempfile.TemporaryDirectory(prefix="minirust-malformed-token-") as directory:
            work = pathlib.Path(directory)
            tokens = work / "tokens.txt"
            log = work / "compiler.log"
            ast = work / "ast.json"
            tokens.write_text("FN\n")
            result = subprocess.run(
                [
                    str(self.binaries["parser"]),
                    str(tokens),
                    str(log),
                    str(ast),
                ],
                text=True,
                capture_output=True,
            )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("malformed token record", result.stderr)

    def test_optimizer_rejects_malformed_tac_references(self):
        invalid_programs = [
            (
                "duplicate label",
                "func main()\nL1:\nL1:\nreturn\nendfunc\n",
                "duplicate label",
            ),
            (
                "undefined callee",
                "func main()\ncall missing, 0\nendfunc\n",
                "undefined function",
            ),
            (
                "wrong argument count",
                "func callee(value)\nreturn\nendfunc\n"
                "func main()\ncall callee, 0\nendfunc\n",
                "wrong argument count",
            ),
            (
                "arithmetic conditional",
                "func main()\nif 1 + 2 goto L1\nL1:\nreturn\nendfunc\n",
                "unsupported TAC instruction",
            ),
        ]
        for label, tac, message in invalid_programs:
            with self.subTest(label=label):
                result = self.optimize_tac(tac)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(message, result.stderr)

    def test_optimizer_simplifies_identities_and_fallthrough_jumps(self):
        result = self.optimize_tac(
            """\
func main(value)
t1 = value + 0
t2 = t1 * 1
t3 = value == value
print_i32 t2
print_i32 t3
goto L1
L1:
return
endfunc
"""
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn(" + 0", result.optimized_tac)
        self.assertNotIn(" * 1", result.optimized_tac)
        self.assertIn("print_i32 value", result.optimized_tac)
        self.assertIn("print_i32 1", result.optimized_tac)
        self.assertNotIn("goto L1", result.optimized_tac)
        self.assertNotIn("L1:", result.optimized_tac)


if __name__ == "__main__":
    unittest.main()

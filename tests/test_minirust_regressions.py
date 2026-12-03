import json
import pathlib
import subprocess
import tempfile
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCES = {
    "lexer": ROOT / "src/lexer.c++",
    "parser": ROOT / "src/RDP.c++",
    "ast_optimizer": ROOT / "src/ast_optimizer.c++",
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
            optimized_ast_path = work / "ast.optimized.json"
            raw_tac_path = work / "program.raw.tac"
            tac_path = work / "program.tac"
            assembly_path = work / "Main.j"
            stages = [
                ("lexer", [str(source_path), str(log_path), str(tokens_path)]),
                ("parser", [str(tokens_path), str(log_path), str(ast_path)]),
                (
                    "ast_optimizer",
                    [str(ast_path), str(optimized_ast_path)],
                ),
                (
                    "tacgen",
                    [
                        str(optimized_ast_path),
                        str(log_path),
                        str(raw_tac_path),
                    ],
                ),
                ("optimizer", [str(raw_tac_path), str(tac_path)]),
                (
                    "jagen",
                    [
                        str(optimized_ast_path),
                        str(tac_path),
                        str(log_path),
                        str(assembly_path),
                    ],
                ),
            ]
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

            outcome = {
                "failed_stage": None,
                "tac": tac_path.read_text(),
                "ast": json.loads(optimized_ast_path.read_text()),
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

    def test_print_rejects_void_expression(self):
        result = self.compile_source(
            "fn nothing() { return; }\n"
            "fn main() { print(nothing()); }\n"
        )
        self.assertEqual(result["failed_stage"], "parser")
        self.assertIn("TYPE_MISMATCH print expression", result["stderr"])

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

    def test_ast_optimizer_folds_expressions_and_prunes_branches(self):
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

import re
from platformio.test.result import TestCase, TestStatus
from platformio.test.runners.base import TestRunnerBase


class CustomTestRunner(TestRunnerBase):
    PASS_RE = re.compile(r"^\s*\[PASS\]\s+(.+?)\s*$")
    FAIL_RE = re.compile(r"^\s*\[FAIL\]\s+(.+?)\s*$")

    def on_testing_line_output(self, line):
        super().on_testing_line_output(line)
        stripped = line.rstrip("\r\n")
        m_pass = self.PASS_RE.match(stripped)
        if m_pass:
            self.test_suite.add_case(TestCase(name=m_pass.group(1), status=TestStatus.PASSED))
            return
        m_fail = self.FAIL_RE.match(stripped)
        if m_fail:
            self.test_suite.add_case(TestCase(name=m_fail.group(1), status=TestStatus.FAILED))

#include "unity.h"
#include "self_test/cooling.h"

TEST_CASE("Self-test ramps down slowly and holds the cooling floor", "[self_test]")
{
    float pwm = SELF_TEST_FAN_START;
    TEST_ASSERT_EQUAL_FLOAT(50.0f, pwm);
    for (int i = 0; i < 120; i++) {
        float next = self_test_fan_step(pwm, 10.0f, 45.0f, 45.0f, 65.0f, 70.0f);
        TEST_ASSERT_TRUE(next <= pwm && pwm - next <= 0.5f);
        TEST_ASSERT_TRUE(next >= 20.0f);
        pwm = next;
    }
    TEST_ASSERT_EQUAL_FLOAT(20.0f, pwm);
}

TEST_CASE("Self-test anticipates a fast rise and honors the configured limit", "[self_test]")
{
    TEST_ASSERT_EQUAL_FLOAT(100.0f, self_test_fan_step(30, 22, 55, 53, 65, 70));
    TEST_ASSERT_EQUAL_FLOAT(100.0f, self_test_fan_step(30, 22, 60, 60, 65, 65));
    TEST_ASSERT_EQUAL_FLOAT(100.0f, self_test_fan_step(30, 22, 65, 65, 65, 70));
}

TEST_CASE("Self-test PID can raise duty immediately but cannot drop it abruptly", "[self_test]")
{
    TEST_ASSERT_EQUAL_FLOAT(80.0f, self_test_fan_step(28, 80, 54, 54, 65, 70));
    TEST_ASSERT_EQUAL_FLOAT(79.5f, self_test_fan_step(80, 22, 53, 54, 65, 70));
}

TEST_CASE("Self-test accepts one sensor only when the board has one channel", "[self_test]")
{
    TEST_ASSERT_EQUAL_FLOAT(48, self_test_control_temp(48, NAN, false));
    TEST_ASSERT_TRUE(isnan(self_test_control_temp(-1, NAN, false)));
    TEST_ASSERT_TRUE(isnan(self_test_control_temp(48, -1, true)));
    TEST_ASSERT_TRUE(isnan(self_test_control_temp(NAN, 48, true)));
    TEST_ASSERT_TRUE(isnan(self_test_control_temp(48, 127, true)));
}

TEST_CASE("Self-test uses the hotter of two channels", "[self_test]")
{
    TEST_ASSERT_EQUAL_FLOAT(62, self_test_control_temp(48, 62, true));
    TEST_ASSERT_EQUAL_FLOAT(62, self_test_control_temp(62, 48, true));
}

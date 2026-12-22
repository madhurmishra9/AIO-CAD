// SPDX-License-Identifier: GPL-3.0-or-later
// Host side of `flutter drive` for the integration tests. CI uses it on the iOS simulator, where
// `flutter test` counts a passing integration test as "no tests ran" (exit 79).
//   flutter drive --driver=test_driver/integration_test.dart --target=integration_test/<test>.dart -d <device>
import 'package:integration_test/integration_test_driver.dart';

Future<void> main() => integrationDriver();

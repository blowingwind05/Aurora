// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import org.junit.Rule
import org.junit.Test

class AuroraMobileJourneyTest {

    @get:Rule
    val composeRule = createAndroidComposeRule<MainActivity>()

    @Test
    fun devicesAccountAndMoreNavigation_matchesMobileSpec() {
        composeRule.onNodeWithText("我的设备").assertIsDisplayed()
        composeRule.onNodeWithText("书房主机").assertIsDisplayed()
        composeRule.onNodeWithText("客厅电脑").assertIsDisplayed()

        composeRule.onNodeWithText("Tailscale").performClick()
        composeRule.onNodeWithText("Tailscale 账户").assertIsDisplayed()
        composeRule.onNodeWithText("林小满").assertIsDisplayed()

        composeRule.onNodeWithText("更多").performClick()
        composeRule.onNodeWithText("设置").performClick()
        composeRule.onNodeWithText("默认输入方式").assertIsDisplayed()
    }
}

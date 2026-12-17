// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.onNodeWithContentDescription
import org.junit.Rule
import org.junit.Test

class AuroraMobileJourneyTest {

    @get:Rule
    val composeRule = createAndroidComposeRule<MainActivity>()

    @Test
    fun devicesAccountAndMoreNavigation_matchesMobileSpec() {
        val tab = SemanticsMatcher.expectValue(SemanticsProperties.Role, Role.Tab)
        composeRule.onNode(tab and hasText("我的设备")).assertIsDisplayed()
        composeRule.onNodeWithContentDescription("刷新设备列表").assertIsDisplayed()

        composeRule.onNode(tab and hasText("Tailscale")).performClick()
        composeRule.onNodeWithText("Tailscale 账户").assertIsDisplayed()
        composeRule.onNodeWithContentDescription("刷新 Tailscale 状态").assertIsDisplayed()

        composeRule.onNode(tab and hasText("更多")).performClick()
        composeRule.onNodeWithText("设置").performClick()
        composeRule.onNodeWithText("默认输入方式").assertIsDisplayed()
        composeRule.onNodeWithContentDescription("返回更多").performClick()
        composeRule.onNodeWithText("关于").performClick()
        composeRule.onNodeWithText("Aurora 远程桌面").assertIsDisplayed()
    }
}

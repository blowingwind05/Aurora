// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.PortForwardRuleItem
import io.github.blowingwind05.aurora.ui.components.AuroraCard
import io.github.blowingwind05.aurora.ui.components.AuroraPrimaryButton
import io.github.blowingwind05.aurora.ui.components.AuroraSecondaryButton
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

@Composable
private fun ToolSubpageHeader(
    title: String,
    subtitle: String,
    onBack: () -> Unit,
    trailing: (@Composable () -> Unit)? = null,
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
        modifier = Modifier
            .fillMaxWidth()
            .padding(bottom = 12.dp),
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier.weight(1f),
        ) {
            Box(
                contentAlignment = Alignment.Center,
                modifier = Modifier
                    .size(40.dp)
                    .clip(RoundedCornerShape(10.dp))
                    .clickable(role = Role.Button, onClick = onBack),
            ) {
                AuroraIcon(kind = AuroraIconKind.ChevronLeft, tint = AuroraColors.Ink, size = 18.dp)
            }
            Spacer(modifier = Modifier.width(4.dp))
            Column {
                Text(
                    text = title,
                    color = AuroraColors.Ink,
                    fontSize = 20.sp,
                    fontWeight = FontWeight.Bold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                Text(
                    text = subtitle,
                    color = AuroraColors.Muted,
                    fontSize = 12.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
        trailing?.invoke()
    }
}

// ============================================================================
// 1. 持久远程终端工作台 (AuroraTerminalScreen — Backed by AuroraAgent `terminal.*`)
// ============================================================================

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun AuroraTerminalScreen(
    state: AuroraUiState,
    device: AuroraDevice,
    onBack: () -> Unit,
    onRunCommand: (String) -> Unit,
    onSendSpecialKey: (String) -> Unit,
    onReconnectSession: () -> Unit,
    onClearOutput: () -> Unit,
) {
    var commandDraft by rememberSaveable { mutableStateOf("") }
    val quickSnippets = remember(device.platform) {
        if (device.platform.equals("macOS", ignoreCase = true)) {
            listOf("uname -a", "top -l 1 | head -n 12", "tmux ls", "df -h", "git status", "ps aux | head -n 10")
        } else {
            listOf("nvidia-smi", "Get-Process | Select -First 10", "ipconfig", "docker ps", "git status", "whoami")
        }
    }
    val geekKeys = remember {
        listOf("Esc", "Tab", "Ctrl+C", "Ctrl+D", "Ctrl+L", "tmux ^B", "|", "~", "/", "-", "↑", "↓")
    }

    Column(modifier = Modifier.fillMaxWidth()) {
        ToolSubpageHeader(
            title = "${device.name} · 远程终端",
            subtitle = if (state.terminalConnected) "AURORA/AGENT/1 持久会话在线（断线不丢上下文）" else "加密通道待命 · 自动回退离线命令沙盒",
            onBack = onBack,
            trailing = {
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                            .clip(RoundedCornerShape(8.dp))
                            .background(AuroraColors.Frame)
                            .clickable(role = Role.Button, onClick = onClearOutput)
                            .padding(horizontal = 10.dp, vertical = 7.dp),
                    ) {
                        Text("清屏", color = AuroraColors.Ink, fontSize = 12.sp, fontWeight = FontWeight.Medium)
                    }
                    Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                            .clip(RoundedCornerShape(8.dp))
                            .background(AuroraColors.PresetSelectedFill)
                            .clickable(role = Role.Button, onClick = onReconnectSession)
                            .padding(horizontal = 10.dp, vertical = 7.dp),
                    ) {
                        Text("重连", color = AuroraColors.Blue, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                    }
                }
            },
        )

        // Quick DevOps command chips
        Row(
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState())
                .padding(bottom = 10.dp),
        ) {
            quickSnippets.forEach { snippet ->
                Box(
                    modifier = Modifier
                        .clip(RoundedCornerShape(999.dp))
                        .background(AuroraColors.White)
                        .border(1.dp, AuroraColors.Line, RoundedCornerShape(999.dp))
                        .clickable { onRunCommand(snippet) }
                        .padding(horizontal = 11.dp, vertical = 6.dp),
                ) {
                    Text(
                        text = snippet,
                        color = AuroraColors.Ink,
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
            }
        }

        // Midnight Slate Terminal Output Viewport
        val scrollState = rememberScrollState()
        Column(
            verticalArrangement = Arrangement.spacedBy(4.dp),
            modifier = Modifier
                .fillMaxWidth()
                .height(310.dp)
                .clip(RoundedCornerShape(14.dp))
                .background(Color(0xFF0D131D))
                .border(1.dp, Color(0xFF233044), RoundedCornerShape(14.dp))
                .verticalScroll(scrollState)
                .padding(14.dp),
        ) {
            state.terminalLines.forEach { line ->
                val textColor = when {
                    line.isSystem -> Color(0xFF60A5FA)
                    line.isCommand -> Color(0xFF34D399)
                    else -> Color(0xFFE2E8F0)
                }
                Text(
                    text = line.text,
                    color = textColor,
                    fontSize = 12.sp,
                    lineHeight = 17.sp,
                    fontFamily = FontFamily.Monospace,
                )
            }
        }

        Spacer(modifier = Modifier.height(10.dp))

        // 2-Row Geek Keybar (inspired by UU Remote terminal_keyboard_page1.json)
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
            modifier = Modifier.fillMaxWidth(),
        ) {
            geekKeys.forEach { keyLabel ->
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier
                        .heightIn(min = 34.dp)
                        .clip(RoundedCornerShape(8.dp))
                        .background(Color(0xFF1D293A))
                        .clickable {
                            if (keyLabel.length == 1 && keyLabel in "|~/-") {
                                commandDraft += keyLabel
                            } else {
                                onSendSpecialKey(keyLabel)
                            }
                        }
                        .padding(horizontal = 10.dp, vertical = 6.dp),
                ) {
                    Text(
                        text = keyLabel,
                        color = Color(0xFFF8FAFC),
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                        fontWeight = FontWeight.Medium,
                    )
                }
            }
        }

        Spacer(modifier = Modifier.height(10.dp))

        // Command Input Row
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            modifier = Modifier.fillMaxWidth(),
        ) {
            Box(
                contentAlignment = Alignment.CenterStart,
                modifier = Modifier
                    .weight(1f)
                    .heightIn(min = 44.dp)
                    .clip(RoundedCornerShape(10.dp))
                    .background(AuroraColors.White)
                    .border(1.dp, AuroraColors.InputBorder, RoundedCornerShape(10.dp))
                    .padding(horizontal = 12.dp, vertical = 8.dp),
            ) {
                if (commandDraft.isEmpty()) {
                    Text(
                        text = "输入 Shell / PowerShell 命令…",
                        color = AuroraColors.DisabledText,
                        fontSize = 13.sp,
                        fontFamily = FontFamily.Monospace,
                    )
                }
                BasicTextField(
                    value = commandDraft,
                    onValueChange = { commandDraft = it },
                    singleLine = true,
                    textStyle = TextStyle(
                        color = AuroraColors.Ink,
                        fontSize = 13.sp,
                        fontFamily = FontFamily.Monospace,
                    ),
                    modifier = Modifier.fillMaxWidth(),
                )
            }

            Box(
                contentAlignment = Alignment.Center,
                modifier = Modifier
                    .height(44.dp)
                    .clip(RoundedCornerShape(10.dp))
                    .background(AuroraColors.Blue)
                    .clickable(role = Role.Button) {
                        val cmd = commandDraft.trim()
                        if (cmd.isNotEmpty()) {
                            onRunCommand(cmd)
                            commandDraft = ""
                        }
                    }
                    .padding(horizontal = 16.dp),
            ) {
                Text("执行", color = AuroraColors.White, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
            }
        }
    }
}

// ============================================================================
// 2. 本地安全端口映射中心 (AuroraPortForwardScreen — Backed by `mobile/tailnet`)
// ============================================================================

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun AuroraPortForwardScreen(
    state: AuroraUiState,
    device: AuroraDevice,
    onBack: () -> Unit,
    onCreateTunnel: (label: String, remotePort: Int, localPort: Int) -> Unit,
    onStopTunnel: (id: String) -> Unit,
    onOpenLocalBrowser: (localPort: Int) -> Unit,
    onCopyText: (String) -> Unit,
) {
    var customLabel by rememberSaveable { mutableStateOf("自定义服务") }
    var remotePortText by rememberSaveable { mutableStateOf("8080") }
    var localPortText by rememberSaveable { mutableStateOf("18080") }

    val servicePresets = remember {
        listOf(
            Triple("Vite 前端开发", 5173, 5173),
            Triple("Ollama / AI WebUI", 3000, 13000),
            Triple("Stable Diffusion", 7860, 17860),
            Triple("JupyterLab", 8888, 18888),
            Triple("SSH 本地入口", 22, 2222),
            Triple("NAS 管理台", 5000, 15000),
        )
    }

    Column(
        verticalArrangement = Arrangement.spacedBy(12.dp),
        modifier = Modifier.fillMaxWidth(),
    ) {
        ToolSubpageHeader(
            title = "${device.name} · 端口映射",
            subtitle = "Tailscale / 局域网隧道 -> 本机 127.0.0.1（零公网暴露）",
            onBack = onBack,
        )

        // Zero-Trust Security Notice Card
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(12.dp))
                .background(AuroraColors.PresetSelectedFill)
                .border(1.dp, Color(0xFFC7DDFB), RoundedCornerShape(12.dp))
                .padding(12.dp),
        ) {
            Text(
                text = "隧道仅监听手机回环地址 127.0.0.1，公共 Wi-Fi 下的其他设备无法探测或访问。支持一键在手机浏览器打开远端开发环境、AI 面板或内网服务。",
                color = AuroraColors.StrongBlue,
                fontSize = 12.sp,
                lineHeight = 17.sp,
            )
        }

        // 1-Tap Presets
        Text("一键常用预设", color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
            modifier = Modifier.fillMaxWidth(),
        ) {
            servicePresets.forEach { (label, rPort, lPort) ->
                Box(
                    modifier = Modifier
                        .clip(RoundedCornerShape(10.dp))
                        .background(AuroraColors.White)
                        .border(1.dp, AuroraColors.Line, RoundedCornerShape(10.dp))
                        .clickable { onCreateTunnel(label, rPort, lPort) }
                        .padding(horizontal = 12.dp, vertical = 9.dp),
                ) {
                    Column {
                        Text(label, color = AuroraColors.Ink, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                        Text("远端 :$rPort → 本地 :$lPort", color = AuroraColors.Muted, fontSize = 11.sp, fontFamily = FontFamily.Monospace)
                    }
                }
            }
        }

        // Custom Port Tunnel Creator
        AuroraCard {
            Column(
                verticalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier.padding(14.dp),
            ) {
                Text("新建自定义转发", color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                    PortInputBox("备注名称", customLabel, { customLabel = it }, Modifier.weight(1.3f))
                    PortInputBox("远端端口", remotePortText, { remotePortText = it.filter(Char::isDigit) }, Modifier.weight(0.85f))
                    PortInputBox("本地端口", localPortText, { localPortText = it.filter(Char::isDigit) }, Modifier.weight(0.85f))
                }
                AuroraPrimaryButton(
                    text = "启动安全映射隧道",
                    onClick = {
                        val rPort = remotePortText.toIntOrNull() ?: 0
                        val lPort = localPortText.toIntOrNull() ?: 0
                        if (rPort in 1..65535) {
                            onCreateTunnel(customLabel.ifBlank { "端口 $rPort" }, rPort, lPort)
                        }
                    },
                )
            }
        }

        // Active Tunnels List
        Text(
            text = "活动映射隧道 (${state.portForwards.size})",
            color = AuroraColors.Ink,
            fontSize = 14.sp,
            fontWeight = FontWeight.SemiBold,
        )
        if (state.portForwards.isEmpty()) {
            AuroraCard {
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(vertical = 24.dp),
                ) {
                    Text("当前没有运行中的端口映射，点击上方预设即可秒级开通", color = AuroraColors.Muted, fontSize = 12.sp)
                }
            }
        } else {
            state.portForwards.forEach { rule ->
                ActiveTunnelCard(
                    rule = rule,
                    onOpenBrowser = { onOpenLocalBrowser(rule.localPort) },
                    onCopy = { onCopyText("http://127.0.0.1:${rule.localPort}") },
                    onStop = { onStopTunnel(rule.id) },
                )
            }
        }
    }
}

@Composable
private fun PortInputBox(
    label: String,
    value: String,
    onValueChange: (String) -> Unit,
    modifier: Modifier = Modifier,
) {
    Column(modifier = modifier) {
        Text(label, color = AuroraColors.Muted, fontSize = 11.sp, modifier = Modifier.padding(bottom = 4.dp))
        Box(
            contentAlignment = Alignment.CenterStart,
            modifier = Modifier
                .fillMaxWidth()
                .height(40.dp)
                .clip(RoundedCornerShape(8.dp))
                .background(AuroraColors.Paper)
                .border(1.dp, AuroraColors.InputBorder, RoundedCornerShape(8.dp))
                .padding(horizontal = 10.dp),
        ) {
            BasicTextField(
                value = value,
                onValueChange = onValueChange,
                singleLine = true,
                textStyle = TextStyle(color = AuroraColors.Ink, fontSize = 13.sp, fontFamily = FontFamily.Monospace),
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }
}

@Composable
private fun ActiveTunnelCard(
    rule: PortForwardRuleItem,
    onOpenBrowser: () -> Unit,
    onCopy: () -> Unit,
    onStop: () -> Unit,
) {
    AuroraCard {
        Column(
            verticalArrangement = Arrangement.spacedBy(8.dp),
            modifier = Modifier.padding(14.dp),
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
                modifier = Modifier.fillMaxWidth(),
            ) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Box(modifier = Modifier.size(8.dp).clip(CircleShape).background(Color(0xFF10B981)))
                    Text(rule.label, color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                }
                Text(
                    text = if (rule.viaTailnet) "Tailscale 隧道" else "局域网直连",
                    color = AuroraColors.Blue,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.Medium,
                )
            }
            Text(
                text = "127.0.0.1:${rule.localPort}  ⇄  ${rule.targetHost}:${rule.remotePort}",
                color = AuroraColors.Muted,
                fontSize = 12.sp,
                fontFamily = FontFamily.Monospace,
            )
            HorizontalDivider(thickness = 1.dp, color = AuroraColors.SubtleDivider)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                AuroraSecondaryButton(text = "浏览器打开", onClick = onOpenBrowser, modifier = Modifier.weight(1f))
                AuroraSecondaryButton(text = "复制地址", onClick = onCopy, modifier = Modifier.weight(1f))
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier
                        .height(40.dp)
                        .clip(RoundedCornerShape(9.dp))
                        .background(AuroraColors.DangerFill)
                        .clickable(role = Role.Button, onClick = onStop)
                        .padding(horizontal = 14.dp),
                ) {
                    Text("停止", color = AuroraColors.DangerText, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
                }
            }
        }
    }
}

// ============================================================================
// 3. 文件快传与剪贴板同步中心 (AuroraFileClipboardScreen — Backed by `AuroraAgent`)
// ============================================================================

@Composable
fun AuroraFileClipboardScreen(
    state: AuroraUiState,
    device: AuroraDevice,
    onBack: () -> Unit,
    onPullRemoteClipboard: () -> Unit,
    onPushLocalClipboard: () -> Unit,
    onPickFileToSend: () -> Unit,
    onRefreshRemoteFiles: () -> Unit,
) {
    Column(
        verticalArrangement = Arrangement.spacedBy(14.dp),
        modifier = Modifier.fillMaxWidth(),
    ) {
        ToolSubpageHeader(
            title = "${device.name} · 文件与剪贴板",
            subtitle = "端到端加密点对点直传 · 自动 SHA-256 完整性校验",
            onBack = onBack,
        )

        // Bidirectional Clipboard Card
        AuroraCard {
            Column(
                verticalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier.padding(14.dp),
            ) {
                Text("跨端剪贴板瞬时同步", color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                if (state.remoteClipboardPreview.isNotBlank()) {
                    Box(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(8.dp))
                            .background(AuroraColors.Paper)
                            .padding(10.dp),
                    ) {
                        Text(
                            text = state.remoteClipboardPreview,
                            color = AuroraColors.Ink,
                            fontSize = 12.sp,
                            maxLines = 3,
                            overflow = TextOverflow.Ellipsis,
                            fontFamily = FontFamily.Monospace,
                        )
                    }
                } else {
                    Text("在电脑复制的链接、代码或验证码可一键拉取到手机，反之亦然。", color = AuroraColors.Muted, fontSize = 12.sp)
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                    AuroraSecondaryButton(text = "拉取电脑剪贴板", onClick = onPullRemoteClipboard, modifier = Modifier.weight(1f))
                    AuroraPrimaryButton(text = "发送手机剪贴板", onClick = onPushLocalClipboard, modifier = Modifier.weight(1f))
                }
            }
        }

        // File Drop Card
        AuroraCard {
            Column(
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(18.dp),
            ) {
                AuroraIcon(kind = AuroraIconKind.FolderSync, tint = AuroraColors.Blue, size = 28.dp)
                Text("发送照片、文档或安装包到电脑", color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                Text("默认存放在被控电脑 ~/Downloads/AuroraShare 安全沙盒目录", color = AuroraColors.Muted, fontSize = 12.sp)
                Spacer(modifier = Modifier.height(2.dp))
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                    AuroraPrimaryButton(text = "选择手机文件发送", onClick = onPickFileToSend, modifier = Modifier.weight(1.3f))
                    AuroraSecondaryButton(text = "刷新远端目录", onClick = onRefreshRemoteFiles, modifier = Modifier.weight(0.9f))
                }
            }
        }

        // Transfer Queue & Remote Share Files
        Text("传输记录与共享目录", color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
        AuroraCard {
            Column(modifier = Modifier.fillMaxWidth()) {
                state.remoteFiles.forEachIndexed { idx, item ->
                    if (idx > 0) HorizontalDivider(thickness = 1.dp, color = AuroraColors.SubtleDivider)
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 14.dp, vertical = 12.dp),
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Text(
                                text = (if (item.directionUpload) "↑ " else "↓ ") + item.fileName,
                                color = AuroraColors.Ink,
                                fontSize = 13.sp,
                                fontWeight = FontWeight.Medium,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                            Text(
                                text = formatBytes(item.sizeBytes) + (item.sha256Short?.let { " · SHA256:$it" } ?: ""),
                                color = AuroraColors.Muted,
                                fontSize = 11.sp,
                                fontFamily = FontFamily.Monospace,
                            )
                        }
                        Text(
                            text = item.statusLabel,
                            color = AuroraColors.Blue,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.SemiBold,
                        )
                    }
                }
            }
        }
    }
}

private fun formatBytes(bytes: Long): String = when {
    bytes >= 1024 * 1024 -> String.format("%.1f MB", bytes / (1024.0 * 1024.0))
    bytes >= 1024 -> String.format("%.1f KB", bytes / 1024.0)
    else -> "$bytes B"
}

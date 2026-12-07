package agent

import "testing"

func TestSensitiveClipboardFormats(t *testing.T) {
	for _, marker := range []string{"ExcludeClipboardContentFromMonitorProcessing", "CanIncludeInClipboardHistory", "Clipboard Viewer Ignore", "plain"} {
		if sensitiveClipboard(func(name string) bool { return name == marker }) != (marker != "plain") {
			t.Fatal(marker)
		}
	}
}

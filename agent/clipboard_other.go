//go:build !windows

package agent

import (
	"context"
	"errors"
	"os/exec"
	"runtime"
	"strings"
)

type boundedOutput struct{ data []byte }

func (output *boundedOutput) Write(data []byte) (int, error) {
	if len(output.data)+len(data) > MaxChunkBytes {
		return 0, errors.New("clipboard exceeds size limit")
	}
	output.data = append(output.data, data...)
	return len(data), nil
}

// Read the formats and the text from one NSPasteboard generation. The fixed
// JXA program also works in the CGO-disabled macOS compatibility binary.
const readPasteboard = `ObjC.import("AppKit");
function run() {
    const board = $.NSPasteboard.generalPasteboard;
    const generation = board.changeCount;
    const types = board.types;
    if (types.containsObject($("org.nspasteboard.ConcealedType")) ||
        types.containsObject($("org.nspasteboard.TransientType")) ||
        board.changeCount !== generation) return;
    const text = board.stringForType($.NSPasteboardTypeString);
    if (text.isNil() || board.changeCount !== generation) return;
    const data = text.dataUsingEncoding($.NSUTF8StringEncoding);
    if (data.length > 262144) throw new Error("clipboard exceeds size limit");
    $.NSFileHandle.fileHandleWithStandardOutput.writeData(data);
}`

func (OSClipboard) Get(ctx context.Context) (string, error) {
	if runtime.GOOS != "darwin" {
		return "", errors.New("OS clipboard unsupported")
	}
	command := exec.CommandContext(ctx, "/usr/bin/osascript", "-l", "JavaScript", "-e", readPasteboard)
	var output boundedOutput
	command.Stdout = &output
	if err := command.Run(); err != nil {
		return "", err
	}
	return string(output.data), nil
}

func (OSClipboard) Set(ctx context.Context, text string) error {
	if runtime.GOOS != "darwin" {
		return errors.New("OS clipboard unsupported")
	}
	if len(text) > MaxChunkBytes {
		return errors.New("clipboard exceeds size limit")
	}
	command := exec.CommandContext(ctx, "/usr/bin/pbcopy")
	command.Stdin = strings.NewReader(text)
	return command.Run()
}

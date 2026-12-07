package agent

import (
	"context"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"sort"
	"strings"
)

func withinRoot(root, path string) bool {
	relative, err := filepath.Rel(root, path)
	return err == nil && !filepath.IsAbs(relative) && relative != ".." && !strings.HasPrefix(relative, ".."+string(filepath.Separator))
}

func (server *Server) safePath(path string) (string, error) {
	if path == "" {
		path = "."
	}
	if strings.ContainsRune(path, 0) {
		return "", invalidParams("invalid path")
	}
	for _, component := range strings.Split(strings.ReplaceAll(path, "\\", "/"), "/") {
		if component == ".." {
			return "", invalidParams("path traversal denied")
		}
	}
	cleaned := filepath.Clean(path)
	if filepath.VolumeName(cleaned) != "" && !filepath.IsAbs(cleaned) {
		return "", invalidParams("drive-relative path denied")
	}
	absolute := cleaned
	if !filepath.IsAbs(absolute) {
		absolute = filepath.Join(server.rootPath, cleaned)
	}
	if !withinRoot(server.rootPath, absolute) {
		return "", invalidParams("path escapes share root")
	}
	relative, err := filepath.Rel(server.rootPath, absolute)
	if err != nil {
		return "", invalidParams("invalid path")
	}
	for _, component := range strings.Split(filepath.ToSlash(relative), "/") {
		if strings.ContainsAny(component, ":\\") || (component != "." && (strings.HasSuffix(component, ".") || strings.HasSuffix(component, " "))) {
			return "", invalidParams("ambiguous or alternate-stream path denied")
		}
	}
	// os.Root is the race-resistant boundary. Also reject aliases (including
	// junctions) before opening them, even on Windows versions where
	// EvalSymlinks leaves a junction path unchanged.
	current := server.rootPath
	for _, part := range strings.Split(filepath.ToSlash(relative), "/") {
		current = filepath.Join(current, part)
		info, err := os.Lstat(current)
		if errors.Is(err, os.ErrNotExist) {
			break
		}
		if err != nil || isFileAlias(info) {
			return "", invalidParams("file alias denied")
		}
	}
	return relative, nil
}

type FileEntry struct {
	Name    string `json:"name"`
	Path    string `json:"path"`
	IsDir   bool   `json:"isDir"`
	Size    int64  `json:"size"`
	ModTime int64  `json:"modTime"`
}

func (server *Server) files(ctx context.Context, method string, params json.RawMessage) (any, error) {
	var request struct {
		Path       string  `json:"path"`
		Offset     int64   `json:"offset"`
		MaxBytes   int     `json:"maxBytes"`
		DataBase64 *string `json:"dataBase64"`
		Truncate   bool    `json:"truncate"`
	}
	if err := decodeParams(params, &request); err != nil {
		return nil, err
	}
	if request.Offset < 0 {
		return nil, invalidParams("offset must be nonnegative")
	}
	server.fileMu.Lock()
	defer server.fileMu.Unlock()
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	path, err := server.safePath(request.Path)
	if err != nil {
		return nil, err
	}
	if method == "fs.list" {
		return server.listFiles(path)
	}
	if path == "." {
		return nil, invalidParams("a file path is required")
	}
	if info, err := server.root.Stat(path); err == nil {
		if !info.Mode().IsRegular() {
			return nil, invalidParams("only regular files are supported")
		}
	} else if method != "fs.upload" || !errors.Is(err, os.ErrNotExist) {
		return nil, errors.New("file unavailable or outside share root")
	}
	if method == "fs.upload" {
		if request.DataBase64 == nil || len(*request.DataBase64) > base64.StdEncoding.EncodedLen(MaxChunkBytes) {
			return nil, invalidParams("dataBase64 is required and must decode to at most 256 KiB")
		}
		data, err := base64.StdEncoding.Strict().DecodeString(*request.DataBase64)
		if err != nil || len(data) > MaxChunkBytes {
			return nil, invalidParams("invalid base64 chunk")
		}
		if request.Truncate && request.Offset != 0 {
			return nil, invalidParams("truncate requires offset zero")
		}
		file, err := server.root.OpenFile(path, os.O_WRONLY|os.O_CREATE, 0600)
		if err != nil {
			return nil, errors.New("cannot open upload inside share root")
		}
		defer file.Close()
		info, err := file.Stat()
		if err != nil {
			return nil, err
		}
		if !info.Mode().IsRegular() {
			return nil, invalidParams("only regular files are supported")
		}
		if request.Truncate {
			if err := file.Truncate(0); err != nil {
				return nil, err
			}
		}
		written, err := file.WriteAt(data, request.Offset)
		if err != nil {
			return nil, err
		}
		if err = file.Sync(); err != nil {
			return nil, err
		}
		info, err = file.Stat()
		if err != nil {
			return nil, err
		}
		return map[string]any{"written": written, "totalSize": info.Size()}, nil
	}
	if request.MaxBytes == 0 {
		request.MaxBytes = 65536
	}
	if request.MaxBytes < 1 || request.MaxBytes > MaxChunkBytes {
		return nil, invalidParams("maxBytes must be between 1 and 262144")
	}
	file, err := server.root.Open(path)
	if err != nil {
		return nil, errors.New("cannot open download inside share root")
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() {
		return nil, invalidParams("only regular files are supported")
	}
	if request.Offset > info.Size() {
		return nil, invalidParams("offset exceeds file size")
	}
	data := make([]byte, min(int64(request.MaxBytes), info.Size()-request.Offset))
	read, err := file.ReadAt(data, request.Offset)
	if err != nil && !errors.Is(err, io.EOF) {
		return nil, err
	}
	data = data[:read]
	digest := sha256.Sum256(data)
	return map[string]any{"dataBase64": base64.StdEncoding.EncodeToString(data), "offset": request.Offset, "size": read, "totalSize": info.Size(), "eof": request.Offset+int64(read) >= info.Size(), "sha256": hex.EncodeToString(digest[:]), "sha256Scope": "chunk"}, nil
}

func (server *Server) listFiles(path string) (any, error) {
	directory, err := server.root.Open(path)
	if err != nil {
		return nil, errors.New("cannot open directory inside share root")
	}
	defer directory.Close()
	children, err := directory.ReadDir(4097)
	if err != nil && !errors.Is(err, io.EOF) {
		return nil, err
	}
	if len(children) > 4096 {
		return nil, errors.New("directory exceeds 4096 entry limit")
	}
	entries := make([]FileEntry, 0, len(children))
	for _, child := range children {
		info, err := child.Info()
		if err != nil {
			return nil, err
		}
		entries = append(entries, FileEntry{Name: child.Name(), Path: filepath.ToSlash(filepath.Join(path, child.Name())), IsDir: info.IsDir(), Size: info.Size(), ModTime: info.ModTime().Unix()})
	}
	sort.Slice(entries, func(first, second int) bool { return entries[first].Name < entries[second].Name })
	return map[string]any{"entries": entries}, nil
}

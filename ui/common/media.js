(function () {
  "use strict";
  if (window.OKDE_MEDIA) return;

  function pathToFileUrl(path) {
    if (!path) return "";
    if (/^file:\/\//i.test(path)) return path;
    return "file://" + String(path).split("/").map(function (part) {
      return encodeURIComponent(part);
    }).join("/");
  }

  function extOf(path) {
    var s = String(path || "");
    var q = s.split("?")[0];
    var i = q.lastIndexOf(".");
    return i >= 0 ? q.slice(i + 1).toLowerCase() : "";
  }

  function basename(path) {
    var s = String(path || "").replace(/\/+$/, "");
    var i = s.lastIndexOf("/");
    return i >= 0 ? s.slice(i + 1) : s;
  }

  function dirname(path) {
    var s = String(path || "").replace(/\/+$/, "");
    var i = s.lastIndexOf("/");
    return i <= 0 ? "/" : s.slice(0, i);
  }

  function joinPath(dir, name) {
    if (!dir) return name;
    return dir === "/" ? "/" + name : String(dir).replace(/\/+$/, "") + "/" + name;
  }

  function formatTime(sec) {
    sec = Number(sec);
    if (!isFinite(sec) || sec < 0) sec = 0;
    var total = Math.floor(sec);
    var h = Math.floor(total / 3600);
    var m = Math.floor((total % 3600) / 60);
    var s = total % 60;
    function p(n) { return n < 10 ? "0" + n : "" + n; }
    return (h > 0 ? h + ":" + p(m) : String(m)) + ":" + p(s);
  }

  function videoExt(ext) {
    return ["mp4", "webm", "ogv", "ogg", "mkv", "mov", "m4v", "avi", "ts", "flv", "3gp"].indexOf(ext) >= 0;
  }

  function audioExt(ext) {
    return ["mp3", "ogg", "oga", "wav", "flac", "m4a", "aac", "opus", "wma"].indexOf(ext) >= 0;
  }

  function subtitleExt(ext) {
    return ext === "vtt" || ext === "srt";
  }

  function srtToVtt(text) {
    var src = String(text || "").replace(/^\uFEFF/, "").replace(/\r\n/g, "\n").replace(/\r/g, "\n");
    if (/^\s*WEBVTT/m.test(src)) return src;
    var blocks = src.split(/\n{2,}/);
    var out = ["WEBVTT", ""];
    blocks.forEach(function (block) {
      var lines = block.split("\n").filter(function (l) { return l.length > 0; });
      if (!lines.length) return;
      var timeIdx = -1;
      for (var i = 0; i < lines.length; i++) {
        if (/\d{1,2}:\d{2}:\d{2}[,.]\d{1,3}\s*-->/.test(lines[i])) { timeIdx = i; break; }
      }
      if (timeIdx < 0) return;
      if (timeIdx > 0 && /^\d+$/.test(lines[0].trim())) lines.shift();
      var tl = lines[0].replace(/,/g, ".");
      out.push(tl);
      for (var j = 1; j < lines.length; j++) out.push(lines[j]);
      out.push("");
    });
    return out.join("\n");
  }

  function subtitleDataUrl(text, ext) {
    var vtt = ext === "srt" ? srtToVtt(text) : String(text || "");
    if (ext !== "srt" && !/^\s*WEBVTT/.test(vtt)) vtt = "WEBVTT\n\n" + vtt;
    return "data:text/vtt;charset=utf-8," + encodeURIComponent(vtt);
  }

  function parseM3U(text, baseDir) {
    var lines = String(text || "").replace(/\r/g, "").split("\n");
    var out = [];
    lines.forEach(function (raw) {
      var line = raw.trim();
      if (!line || line.charAt(0) === "#") return;
      var path = line;
      if (!/^(\/|[a-zA-Z]:[\\/]|file:\/\/)/.test(path)) {
        if (path.indexOf("/") < 0) path = joinPath(baseDir || "", path);
        else if (!/^\//.test(path)) path = joinPath(baseDir || "", path);
      }
      path = path.replace(/^file:\/\//i, "");
      try { path = decodeURIComponent(path); } catch (e) {}
      out.push({ path: path, name: basename(path) });
    });
    return out;
  }

  function buildM3U(tracks) {
    var out = ["#EXTM3U"];
    (tracks || []).forEach(function (t) {
      out.push("#EXTINF:-1," + (t.name || basename(t.path)));
      out.push(t.path);
    });
    return out.join("\n") + "\n";
  }

  window.OKDE_MEDIA = {
    pathToFileUrl: pathToFileUrl,
    extOf: extOf,
    basename: basename,
    dirname: dirname,
    joinPath: joinPath,
    formatTime: formatTime,
    isVideo: function (p) { return videoExt(extOf(p)); },
    isAudio: function (p) { return audioExt(extOf(p)); },
    isSubtitle: function (p) { return subtitleExt(extOf(p)); },
    srtToVtt: srtToVtt,
    subtitleDataUrl: subtitleDataUrl,
    parseM3U: parseM3U,
    buildM3U: buildM3U
  };
})();
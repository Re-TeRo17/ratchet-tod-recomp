-- Original code written from this specification (docs/OPTIONS_PAGE_SPEC.md)
-- to replace the game's Options page handler.
-- It contains no code of the game.

-- host call through the bridge; any failure or non-number result gives -1
function self:b(op, a, c)
  if self.br then
    local ok, v = pcall(self.br, op, a, c)
    if ok and type(v) == "number" then
      return v
    end
  end
  return -1
end

-- decode a host text id into a string (cached)
function self:txt(id)
  -- rejects "none" (-1) and NaN, which cannot be a table key
  if not (id >= 0) then
    return ""
  end
  local s = self.cache[id]
  if s then
    return s
  end
  s = ""
  local i = 1
  while i < 300 do
    local k = self:b(7, id, i)
    if k < 1 then
      break
    end
    s = s .. (self.ch[k] or "")
    i = i + 1
  end
  self.cache[id] = s
  return s
end

function self:slot(k)
  return self.og:getChildByIndex(k)
end

-- draw one slot
function self:row(k)
  local s = self:slot(k)
  local n = self.top + k
  local e = self.L[n]
  local lab = ""
  local val = ""
  local bo = 0
  if e then
    lab = e.l
    if e.x then
      lab = self:txt(159)
      local id = 166
      if self.cur == 1 then
        id = 160
      elseif self.cur == 2 then
        id = 161
      end
      val = self:txt(id)
    elseif e.r then
      lab = self:txt(self:b(3, e.r, 0))
      val = self:txt(self:b(1, e.r, 0))
    elseif e.y then
      if e.g() then
        val = e.y
      else
        val = e.y + 1
      end
    else
      local v = e.g()
      bo = 100
      s.bar.value.scale.x = v * self.sc
      s.bar.value.position.x = (v - 1) * self.sc * 50
    end
  end
  s.bar.opacity = bo
  s.bar.scale:set(1, 1, 1)
  SetLocalizedText(s.optLabel, lab)
  SetLocalizedText(s.optValue, val)
  local c = self.cn
  local o = 60
  if n == self.sel then
    c = self.cs
    o = 100
  end
  local t = s.optLabel
  t.textColor:setColor(c)
  t.opacity = o
  t.scale:set(1, 1, 1)
  t = s.optValue
  t.textColor:setColor(c)
  t.opacity = o
  t.scale:set(1, 1, 1)
end

-- draw all slots, highlight and description
function self:all()
  for k = 1, self.K do
    self:row(k)
  end
  local e = self.L[self.sel]
  if not e then
    SetLocalizedText(self.ds, "")
    return
  end
  local m = self:slot(self.sel - self.top).lastGlobalTransform
  self.hl.position:set(m._41, m._42, self.hl.position.z)
  local d = e.d
  if e.x then
    d = self:txt(163)
  elseif e.r then
    d = self:txt(self:b(4, e.r, 0))
    local id = self:b(6, e.r, 0)
    if id > 0 then
      d = d .. self:txt(id)
    end
  end
  SetLocalizedText(self.ds, d)
end

function self:win()
  if self.sel <= self.top then
    self.top = self.sel - 1
  end
  if self.sel > self.top + self.K then
    self.top = self.sel - self.K
  end
end

-- page title object; errors if the parent is missing (caller uses pcall)
function self:pn()
  return self.og.parent.Page_name2
end

-- list of the current section, plus the page title
function self:build()
  self.L = {}
  if self.head then
    table.insert(self.L, { x = 1 })
  end
  if self.cur == 1 then
    for i = 1, 6 do
      table.insert(self.L, self.G[i])
    end
  end
  for r = 1, self.N do
    if self.S[r] == self.cur then
      table.insert(self.L, { r = r })
    end
  end
  if self.br then
    local ok, o = pcall(self.pn, self)
    -- a host without text 167 has no titles: leave the scene's own
    if ok and o and self:txt(167) ~= "" then
      local id = 162 + self.cur
      if self.cur == 1 then
        id = 167
      end
      local s = self:txt(id)
      if s ~= "" then
        SetLocalizedText(o, s)
      end
    end
  end
end

function self:has(c)
  for r = 1, self.N do
    if self.S[r] == c then
      return true
    end
  end
  return false
end

-- previous / next section in the order 1, 2, 4
function self:turn(d)
  local nx = { [1] = 2, [2] = 4, [4] = 1 }
  if d < 0 then
    nx = { [1] = 4, [4] = 2, [2] = 1 }
  end
  local c = nx[self.cur]
  while c ~= 1 and not self:has(c) do
    c = nx[c]
  end
  self.cur = c
  self:build()
  self.sel = 1
  self.top = 0
  self:all()
end

function self:mv(d)
  local n = table.getn(self.L)
  if n < 1 then
    return
  end
  local s = self.sel + d
  if s > n then
    s = 1
  end
  if s < 1 then
    s = n
  end
  self.sel = s
  self:win()
  EffectEvent(EVENT_GAINED_FOCUS, CLASS_HIGHLIGHT_BOX)
  self:all()
end

function self:chg(d)
  local e = self.L[self.sel]
  if not e then
    return
  end
  if e.x then
    EffectEvent(EVENT_SUCCESS, CLASS_BUTTON)
    self:turn(d)
    return
  end
  if e.r then
    EffectEvent(EVENT_SUCCESS, CLASS_BUTTON)
    self:b(2, e.r, d)
  elseif e.y then
    EffectEvent(EVENT_SUCCESS, CLASS_BUTTON)
    e.s(not e.g())
  else
    local v = e.g()
    if (d < 0 and v < 0.001) or (d > 0 and v > 0.999) then
      EffectEvent(EVENT_FAILED, CLASS_HIGHLIGHT_BOX)
      return
    end
    v = v + 0.1 * d
    if v < 0.001 then
      v = 0
    end
    if v > 0.999 then
      v = 1
    end
    e.s(v)
    EffectEvent(EVENT_SUCCESS, CLASS_BUTTON)
  end
  self:row(self.sel - self.top)
end

function self:chars()
  return {
    -- CH-BEGIN
    [1] = " ", [2] = "%", [3] = "'", [4] = "(", [5] = ")", [6] = ",", [7] = "-", [8] = ".", [9] = "/",
    [10] = "0", [11] = "1", [12] = "2", [13] = "3", [14] = "4", [15] = "5", [16] = "6", [17] = "7",
    [18] = "8", [19] = "9", [20] = ":", [21] = ";", [22] = "=",
    [23] = "A", [24] = "B", [25] = "C", [26] = "D", [27] = "E", [28] = "F", [29] = "G", [30] = "H",
    [31] = "I", [32] = "J", [33] = "K", [34] = "L", [35] = "M", [36] = "N", [37] = "O", [38] = "P",
    [39] = "Q", [40] = "R", [41] = "S", [42] = "T", [43] = "U", [44] = "V", [45] = "W", [46] = "X",
    [47] = "Y", [48] = "Z",
    [49] = "a", [50] = "b", [51] = "c", [52] = "d", [53] = "e", [54] = "f", [55] = "g", [56] = "h",
    [57] = "i", [58] = "j", [59] = "k", [60] = "l", [61] = "m", [62] = "n", [63] = "o", [64] = "p",
    [65] = "q", [66] = "r", [67] = "s", [68] = "t", [69] = "u", [70] = "v", [71] = "w", [72] = "x",
    [73] = "y", [74] = "z",
    [75] = "\195\129", [76] = "\195\130", [77] = "\195\131", [78] = "\195\132", [79] = "\195\133",
    [80] = "\195\134", [81] = "\195\135", [82] = "\195\136", [83] = "\195\137", [84] = "\195\138",
    [85] = "\195\141", [86] = "\195\147", [87] = "\195\148", [88] = "\195\149", [89] = "\195\150",
    [90] = "\195\152", [91] = "\195\156",
    [92] = "\195\160", [93] = "\195\161", [94] = "\195\162", [95] = "\195\163", [96] = "\195\164",
    [97] = "\195\165", [98] = "\195\166", [99] = "\195\167", [100] = "\195\168", [101] = "\195\169",
    [102] = "\195\170", [103] = "\195\173", [104] = "\195\177", [105] = "\195\179", [106] = "\195\180",
    [107] = "\195\181", [108] = "\195\182", [109] = "\195\184", [110] = "\195\187", [111] = "\195\188",
    [112] = "\195\185", [113] = "?", [114] = "\194\191", [115] = "\195\128", [116] = "\195\140",
    [117] = "\195\178", [118] = "\195\186", [119] = "\195\153"
    -- CH-END
  }
end

function self:onInitialize()
  self:_useOnActivateDeactivate()
  self.og = self:getObjectReference("optGroup")
  self.hl = self:getObjectReference("highlight")
  self.ds = self:getObjectReference("desc")
  local bc = self:getObjectReference("barControl")
  self.sc = bc.value.scale.x
  self.K = self.og:getNumChildren()
  self.cs = Color:new(255, 255, 255, 100)
  self.cn = Color:new(145, 164, 190, 100)
  self.top = 0
  self.sel = 1
  self.cache = {}
  self.L = {}
  self.br = is_rumble_on
  self.ch = self:chars()
  self.G = {
    [1] = { l = 0, d = 1, g = get_sound_vol, s = set_sound_vol },
    [2] = { l = 2, d = 3, g = get_music_vol, s = set_music_vol },
    [3] = { l = 4, d = 5, g = get_voice_vol, s = set_voice_vol },
    [4] = { l = 8, d = 9, g = is_help_text_on, s = set_help_text_on, y = 22 },
    [5] = { l = 10, d = 11, g = is_subtitles_on, s = set_subtitles_on, y = 22 },
    [6] = { l = 20, d = 21, g = get_surround_on, s = set_surround_on, y = 26 }
  }
  self.N = 0
  self.S = {}
  local ok, v = pcall(self.br)
  if ok and v == 7071 then
    local n = self:b(0, 0, 0)
    -- guard against a garbage row count
    if n > 200 then
      n = 200
    end
    self.N = n
    for r = 1, n do
      local c = self:b(11, r, 0)
      if c ~= 2 and c ~= 3 and c ~= 4 then
        c = 1
      end
      self.S[r] = c
    end
  else
    self.br = nil
  end
end

function self:onActivate()
  self:fireEvent(Event:new("onPostActivate"))
  for k = 1, self.K do
    local s = self:slot(k)
    SetLocalizedText(s.optLabel, "")
    SetLocalizedText(s.optValue, "")
    s.bar.opacity = 0
  end
  SetLocalizedText(self.ds, "")
  self.cache = {}
  -- must come before any value is read
  local last = self:b(5, 0, 0)
  -- the host answers this once: ask once per activation
  local p = self:b(23, 0, 0)
  self.head = false
  self.cur = 1
  if p == 1 or p == 2 or p == 3 or p == 4 then
    self.cur = p
  elseif self.br then
    self.head = true
  end
  self:build()
  local n = table.getn(self.L)
  if self.sel > n then
    self.sel = 1
  end
  if last == 1 and n > 0 then
    self.sel = n
  end
  if self.top > n - self.K then
    self.top = n - self.K
  end
  if self.top < 0 then
    self.top = 0
  end
  self:win()
  self:all()
end

function self:onPostActivate()
end

function self:onUp()
  self:mv(-1)
end

function self:onDown()
  self:mv(1)
end

function self:onLeft()
  self:chg(-1)
end

function self:onRight()
  self:chg(1)
end

function self:onBack()
  -- page closing: returns once the host's question (if any) is answered
  self:b(10, 0, 0)
  scene:goToSlide(1)
end

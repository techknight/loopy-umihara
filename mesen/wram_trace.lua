-- wram_trace.lua: at the kernel's wait for the next NMI (80:80ED, first
-- time in each frame that $0200 still equals A's low byte -- the same point
-- the port's frame hook uses, src/snes/run.c), log an FNV-1a hash of work
-- RAM $0000-$1FFF every frame and of $7E:2000-$7F:FFFF every 30th frame
-- ("-" otherwise: reading 128 KB through emu.read every frame outruns
-- Mesen's script time limit), plus some cells.
-- With DUMP_AT=n: hex dump of $0000-$1FFF at frame n (ref/wram_f<n>.hex);
-- with DUMP_HIGH=1 the dump covers all of work RAM.
-- Output: ref/wram_trace.txt

local MAXF = STOP_FRAME or 600

-- Mesen powers work RAM up with random bytes; reset (80:8000-806D) leaves
-- $7E:1800-19FF's edges and $7E:8000-FFFF uncleared. The port starts from
-- zeros, so the original is given zeros too, before its first instruction.
local zeroed = false
emu.addMemoryCallback(function()
	if zeroed then return end
	zeroed = true
	for i = 0, 0x1FFFF do emu.write(i, 0, emu.memType.snesWorkRam) end
end, emu.callbackType.exec, 0x808000, 0x808000, emu.cpuType.snes, emu.memType.snesMemory)
local frame = 0
local last200 = -1
local W = emu.memType.snesWorkRam

local function fnv(first, last)
	local h = 2166136261
	for i = first, last do
		h = ((h ~ emu.read(i, W)) * 16777619) & 0xFFFFFFFF
	end
	return h
end

um.out("wram_trace.txt", "# frame low(0000-1FFF) high(2000-1FFFF,every30) 0200 023E 025B 0204 0240")
-- 80:80EA (LDA $0200) runs once a frame, just before the wait loop at
-- 80:80ED; neither instruction writes memory, so work RAM here is what the
-- port's hook sees. (Hooking 80:80ED itself meant thousands of callbacks a
-- frame and Mesen stopped the script.)
emu.addMemoryCallback(function()
	local v200 = um.r8(0x200)
	frame = frame + 1
	local high = "-"
	if frame % 30 == 0 then high = string.format("%08X", fnv(0x2000, 0x1FFFF)) end
	um.out("wram_trace.txt", string.format("%d %08X %s %02X %04X %02X %04X %04X", frame,
		fnv(0x0000, 0x1FFF), high, v200, um.r16(0x23E), um.r8(0x25B),
		um.r16(0x204), um.r16(0x240)))
	if DUMP_AT and frame == DUMP_AT then
		local last = DUMP_HIGH and 0x1FFFF or 0x1FFF
		local t = {}
		for i = 0, last do
			t[#t + 1] = string.format("%02X", emu.read(i, W))
			if #t == 32 then
				um.out(string.format("wram_f%d.hex", frame), string.format("%05X ", i - 31) .. table.concat(t))
				t = {}
			end
		end
	end
	if frame >= MAXF then um.stop(0) end
end, emu.callbackType.exec, 0x8080EA, 0x8080EA, emu.cpuType.snes, emu.memType.snesMemory)

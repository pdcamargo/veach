--!strict
-- The lava fields' hook (docs/guides/biomes.md): run once per body in the generator sandbox (ADR 0070), with the
-- body's physical record as ctx.params, before its terrain is lowered. It writes each declared output as one f64;
-- features read them with { "hook": "<name>" }. A hotter, heavier world has more volcanoes.
return function(ctx, _inputs, outputs)
	local p = ctx.params
	-- Surface gravity in m/s^2 and mean temperature in K, physical (never scaled).
	local heat = math.clamp((p.temperature_k - 200) / 300, 0, 1)
	local mass = math.clamp(p.gravity / 9.81, 0.3, 2)
	local chance = math.clamp(0.2 + 0.35 * heat * mass + 0.05 * ctx.random(1), 0.05, 0.9)
	buffer.writef64(outputs.volcano_chance, 0, chance)
end

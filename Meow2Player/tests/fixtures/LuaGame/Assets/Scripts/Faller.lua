-- Faller: the Player's smoke test game. Checks that its body falls (physics runs) and writes its height into the
-- "Height" label (the game UI runs). A failed check is an error, which stops the script: the smoke test sees it.
local Faller = {}

function Faller:onStart()
    self._startY = self.entity:position()[2]
    self._label = scene.find("Height")
    if self._label == nil then
        error("no Height label")
    end
end

function Faller:onUpdate(dt)
    local y = self.entity:position()[2]
    self._label:setText(string.format("Height %.2f m", y))
    if time.seconds() > 0.3 and y >= self._startY then
        error("the body doesn't fall: physics isn't running")
    end
end

return Faller

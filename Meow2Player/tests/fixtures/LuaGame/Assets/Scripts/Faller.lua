-- Faller: the Player's smoke test game. Checks that its body falls (physics runs) and writes its height into the
-- "Height" label (the game UI runs). Then it saves the game and starts its scene again through a loading screen, and
-- checks that the kept value and the save are there. A failed check is an error, which stops the script: the smoke test sees it.
local Faller = {}

function Faller:onStart()
    self._startY = self.entity:position()[2]
    self._label = scene.find("Height")
    if self._label == nil then
        error("no Height label")
    end
    if game.get("round", 1) == 1 then
        save.delete("smoke")
        if save.read("smoke") ~= nil then
            error("a deleted save is still there")
        end
    else
        local saved = save.read("smoke")
        if saved == nil or saved.score ~= 7 or saved.name ~= "Mïau" or save.version("smoke") ~= 2 then
            error("the save doesn't read back")
        end
    end
end

-- Called every step by Faller.m2tree: behaviour trees run in packed games too.
function Faller:count(dt)
    self.entity:setBlackboard("steps", self.entity:blackboard("steps") + 1)
    return "running"
end

function Faller:onUpdate(dt)
    local y = self.entity:position()[2]
    self._label:setText(string.format("Height %.2f m", y))
    if time.seconds() > 0.3 and y >= self._startY then
        error("the body doesn't fall: physics isn't running")
    end
    if time.seconds() > 0.3 and self.entity:blackboard("steps") < 5 then
        error("the behaviour tree doesn't run")
    end
    if time.seconds() > 0.35 and game.get("round", 1) == 1 then
        game.set("round", 2)
        save.write("smoke", { score = 7, name = "Mïau" }, 2)
        scene.open("Main", { loading = "Loading" })
    end
end

return Faller

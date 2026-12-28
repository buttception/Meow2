using Meow2;

// Faller: the Player's smoke test game in C#, compiled when the game is packed. Checks that its body falls (physics
// runs) and writes its height into the "Height" label (the game UI runs). Then it saves the game and starts its
// scene again through a loading screen, and checks that the kept value and the save are there. A failed check throws,
// which stops the script: the smoke test sees it.
public class Faller : Script
{
    private double _startY;
    private Entity _label;

    public void OnStart()
    {
        _startY = Entity.Position()[1];
        _label = Scene.Find("Height");
        if (_label.IsNone)
        {
            throw new System.InvalidOperationException("no Height label");
        }
        if (System.Convert.ToInt64(Game.Get("round", 1)) == 1)
        {
            Save.Delete("smoke");
            if (Save.Read("smoke") != null)
            {
                throw new System.InvalidOperationException("a deleted save is still there");
            }
            return;
        }
        Record? saved = Save.Read("smoke");
        if (saved == null || saved.GetNumber("score") != 7 || saved.GetString("name") != "Mïau" ||
            Save.Version("smoke") != 2)
        {
            throw new System.InvalidOperationException("the save doesn't read back");
        }
    }

    // Called every step by Faller.m2tree: behaviour trees run in packed games too.
    public string Count(float dt)
    {
        Entity.SetBlackboard("steps", System.Convert.ToDouble(Entity.Blackboard("steps")) + 1);
        return "running";
    }

    public void OnUpdate(float dt)
    {
        double y = Entity.Position()[1];
        _label.SetText($"Height {y:F2} m");
        if (Time.Seconds() > 0.3 && y >= _startY)
        {
            throw new System.InvalidOperationException("the body doesn't fall: physics isn't running");
        }
        if (Time.Seconds() > 0.3 && System.Convert.ToDouble(Entity.Blackboard("steps")) < 5)
        {
            throw new System.InvalidOperationException("the behaviour tree doesn't run");
        }
        if (Time.Seconds() > 0.35 && System.Convert.ToInt64(Game.Get("round", 1)) == 1)
        {
            Game.Set("round", 2);
            Save.Write("smoke", new Record { { "score", 7 }, { "name", "Mïau" } }, 2);
            Scene.Open("Main", new Record { { "loading", "Loading" } });
        }
    }
}

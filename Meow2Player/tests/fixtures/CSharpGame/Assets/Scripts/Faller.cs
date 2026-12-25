using Meow2;

// Faller: the Player's smoke test game in C#, compiled when the game is packed. Checks that its body falls (physics
// runs) and writes its height into the "Height" label (the game UI runs). A failed check throws, which stops the
// script: the smoke test sees it.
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
    }
}

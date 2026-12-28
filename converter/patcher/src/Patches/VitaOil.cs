using Mono.Cecil;
using Mono.Cecil.Cil;

namespace AsmPatch;

/// The oil camera draws into an R8 texture, which OpenGL ES 2 does not have: without it Unity would let that camera
/// draw over the screen. ARGB32 holds the same red channel.
sealed class VitaOil : Patch
{
    public override string Name => "vita-oil";
    public override string Summary => "Use ARGB32 instead of R8 for the oil render texture";
    public override bool OptIn => true;

    public override Result Run(Game game, bool apply)
    {
        var main = game.Load("Assembly-CSharp");
        if (main == null) return Result.Failed("Assembly-CSharp is missing");
        var hits = main.MainModule.GetTypes().SelectMany(t => t.Methods).Where(m => m.HasBody)
            .SelectMany(m => m.Body.Instructions).Where(i => i.OpCode == OpCodes.Newobj && i.Operand is MethodReference c &&
                c.DeclaringType.FullName == "UnityEngine.RenderTexture" && c.Parameters.Count == 4 &&
                i.Previous.OpCode == OpCodes.Ldc_I4_S && (sbyte) i.Previous.Operand == 16).ToList();
        if (hits.Count != 1) return Result.Failed($"expected one R8 texture, found {hits.Count}");
        if (apply) { hits[0].Previous.OpCode = OpCodes.Ldc_I4_0; hits[0].Previous.Operand = null; game.MarkChanged(main); }
        var result = new Result { Outcome = Outcome.Applied };
        result.Details.Add("Assembly-CSharp.dll: oil render texture R8 -> ARGB32");
        return result;
    }
}

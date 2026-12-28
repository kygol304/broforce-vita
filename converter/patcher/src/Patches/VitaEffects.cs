using Mono.Cecil;
using Mono.Cecil.Cil;

namespace AsmPatch;

/// Three things BelmanteGu/BroforceAndroid (MIT) found on phones and that hold for the Vita as well:
/// Amplify Color and the Standard Assets image effects black the picture out on OpenGL ES (and cost a full screen
/// pass each), and the default save thumbnail copies raw bytes between textures of different formats, which throws
/// and stops a new campaign from being created.
sealed class VitaEffects : Patch
{
    public override string Name => "vita-effects";
    public override string Summary => "Turn off the heavy image effects and make the default save thumbnail format independent";
    public override bool OptIn => true;

    static MethodDefinition? Find(ModuleDefinition m, string type, string method, int count) =>
        m.GetTypes().Where(t => t.FullName == type).SelectMany(t => t.Methods).SingleOrDefault(x => x.Name == method && x.Parameters.Count == count);

    /// this.notSupported(); return false;
    static void AlwaysUnsupported(MethodDefinition check, MethodDefinition notSupported)
    {
        var b = check.Body; b.Instructions.Clear(); b.ExceptionHandlers.Clear(); b.Variables.Clear();
        var il = b.GetILProcessor();
        il.Emit(OpCodes.Ldarg_0);
        if (notSupported.Parameters.Count == 1) il.Emit(OpCodes.Ldnull);
        il.Emit(OpCodes.Callvirt, notSupported);
        if (notSupported.ReturnType.FullName != "System.Void") il.Emit(OpCodes.Pop);
        il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Ret);
    }

    public override Result Run(Game game, bool apply)
    {
        var main = game.Load("Assembly-CSharp"); var us = game.Load("Assembly-UnityScript-firstpass");
        if (main == null || us == null) return Result.Failed("an assembly is missing");
        var m = main.MainModule;
        var lutCheck = Find(m, "AmplifyColorBase", "CheckSupport", 0); var lutNo = Find(m, "AmplifyColorBase", "ReportNotSupported", 1);
        var fxCheck = Find(us.MainModule, "PostEffectsBase", "CheckSupport", 1); var fxNo = Find(us.MainModule, "PostEffectsBase", "NotSupported", 0);
        var thumb = Find(m, "SaveSlotsMenu", "SaveDefaultThumbnail", 1);
        if (lutCheck == null || lutNo == null || fxCheck == null || fxNo == null || thumb == null) return Result.Failed("a method is missing");
        var calls = m.GetTypes().SelectMany(t => t.Methods).Where(x => x.HasBody).SelectMany(x => x.Body.Instructions).Select(i => i.Operand).OfType<MethodReference>()
            .Where(r => r.DeclaringType.FullName == "UnityEngine.Texture2D").ToList();
        var get = calls.FirstOrDefault(r => r.Name == "GetPixels32" && r.Parameters.Count == 0);
        var set = calls.FirstOrDefault(r => r.Name == "SetPixels32" && r.Parameters.Count == 1);
        var rawGet = thumb.Body.Instructions.Where(i => i.Operand is MethodReference { Name: "GetRawTextureData" }).ToList();
        var rawSet = thumb.Body.Instructions.Where(i => i.Operand is MethodReference { Name: "LoadRawTextureData" }).ToList();
        if (get == null || set == null || rawGet.Count != 1 || rawSet.Count != 1) return Result.Failed("the thumbnail code is not the expected one");
        if (apply)
        {
            AlwaysUnsupported(lutCheck, lutNo); AlwaysUnsupported(fxCheck, fxNo);
            rawGet[0].Operand = get; rawSet[0].Operand = set;
            game.MarkChanged(main); game.MarkChanged(us);
        }
        var result = new Result { Outcome = Outcome.Applied };
        result.Details.Add("Assembly-CSharp.dll: Amplify Color off, save thumbnail copied by pixels");
        result.Details.Add("Assembly-UnityScript-firstpass.dll: Standard Assets image effects off");
        return result;
    }
}

/// Odin's static constructor reads a float at an odd address to learn whether the processor can, and waits for the
/// signal Android would send. On the Vita that read ended the game. Answer the question instead: no.
sealed class VitaUnaligned : Patch
{
    public override string Name => "vita-unaligned";
    public override string Summary => "Do not probe unaligned float reads in OdinSerializer";
    public override bool OptIn => true;

    public override Result Run(Game game, bool apply)
    {
        var odin = game.Load("Sisus.OdinSerializer");
        var info = odin?.MainModule.GetType("Sisus.OdinSerializer.ArchitectureInfo");
        var init = info?.Methods.SingleOrDefault(m => m.Name == ".cctor");
        var field = info?.Fields.SingleOrDefault(f => f.Name == "Architecture_Supports_Unaligned_Float32_Reads");
        if (init == null || field == null || !init.Body.Instructions.Any(i => i.OpCode == OpCodes.Ldind_R4)) return Result.Failed("Odin's probe is not the expected one");
        if (apply)
        {
            init.Body = new MethodBody(init);
            var il = init.Body.GetILProcessor();
            il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Stsfld, field); il.Emit(OpCodes.Ret);
            game.MarkChanged(odin!);
        }
        var result = new Result { Outcome = Outcome.Applied };
        result.Details.Add("Sisus.OdinSerializer.dll: unaligned float reads reported as unsupported, without the probe");
        return result;
    }
}

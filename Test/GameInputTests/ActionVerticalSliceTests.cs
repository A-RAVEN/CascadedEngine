using System;
using System.Collections.Generic;
using System.Numerics;
using Cascaded.Animation;
using Cascaded.Samples.ActionVerticalSlice3D;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Input;

/// <summary>
/// GAME-01 ActionVerticalSlice3D contract tests (links only the sample's pure-CPU ActionSliceAnimGraph.cs):
/// 1) declarative FSM topology (zero warnings) & transition semantics;
/// 2) BlendSpace1D SyncMarkers / DominantOnly footstep events / loop duration;
/// 3) AnimPipelineRuntime montage contract: AttackLight + Dodge interrupt flushes HitboxActive.End synchronously,
///    Invulnerable window pairing, Inertializer 0.15s request, on-demand AnimDebugRegistry snapshot & dispose check;
/// 4) looped BlendSpace footstep counting at Walk/Run/mixed gait;
/// 5) 20-degree slope Component-Space TwoBoneIK foot placement error &lt; 1e-3 with root drop 0.10 (and unreachable clamp);
/// 6) additive gameplay input channels (Shift 340/344, J, K, Escape) preserving legacy snapshot ctors.
/// </summary>
internal static class ActionVerticalSliceTests
{
    private static void Check(bool cond, string message)
    {
        if (!cond) throw new InvalidOperationException("ActionVerticalSliceTests: " + message);
    }

    internal static void Run()
    {
        StateMachine_Topology_ZeroWarnings_And_TransitionSemantics();
        BlendSpace1D_SyncMarkers_DominantOnlyEvents_And_LoopDuration();
        MontageRuntime_AttackDodgeInterrupt_FlushesHitboxEnd_And_Inertializer();
        BlendSpaceFootsteps_CycleCrossing_CountsWalkAndRun();
        FootIk_20DegreeSlope_TwoBoneIK_ErrorUnderTolerance_And_UnreachableAdversarial();
        GameInput_AdditiveChannels_ShiftJkEscape_And_LegacySnapshotCtors();
        ActionSliceInputMap_DefaultAndRebindRoundTrip();
        Console.WriteLine("PASS: GAME-01 ActionVerticalSliceTests (FSM topology 0-warning, BlendSpace sync/footsteps, montage interrupt must-End, 20deg slope foot IK, additive Shift/J/K/Escape input, ActionSliceInputMap rebind round-trip)");
    }

    // ------------------------------------------------------------------
    // Helpers
    // ------------------------------------------------------------------

    private static AnimationClip MakeClip(string name, float duration)
    {
        return new AnimationClip
        {
            Duration = duration,
            DefaultLoop = true,
            Tracks = Array.Empty<AnimationJointTrack>(),
            Events = Array.Empty<AnimationEvent>(),
        };
    }

    private static AnimationClip MakeRootRotationClip(float duration, float angleZRadians)
    {
        var q = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, angleZRadians);
        return new AnimationClip
        {
            Duration = duration,
            DefaultLoop = true,
            Events = Array.Empty<AnimationEvent>(),
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root",
                    JointIndex = ActionSliceSkeleton.Root,
                    RotationTimes = new[] { 0f, duration },
                    RotationValues = new[] { q, q },
                },
            },
        };
    }

    private static float SignedAngleZ(Quaternion q)
    {
        if (q.W < 0f) q = new Quaternion(-q.X, -q.Y, -q.Z, -q.W);
        return 2f * MathF.Atan2(q.Z, q.W);
    }

    private static bool AllFinite(ReadOnlySpan<Matrix4x4> values)
    {
        for (int i = 0; i < values.Length; ++i)
        {
            var m = values[i];
            if (!float.IsFinite(m.M11) || !float.IsFinite(m.M12) || !float.IsFinite(m.M13) || !float.IsFinite(m.M14) ||
                !float.IsFinite(m.M21) || !float.IsFinite(m.M22) || !float.IsFinite(m.M23) || !float.IsFinite(m.M24) ||
                !float.IsFinite(m.M31) || !float.IsFinite(m.M32) || !float.IsFinite(m.M33) || !float.IsFinite(m.M34) ||
                !float.IsFinite(m.M41) || !float.IsFinite(m.M42) || !float.IsFinite(m.M43) || !float.IsFinite(m.M44))
                return false;
        }
        return true;
    }

    // ------------------------------------------------------------------
    // 1. Declarative FSM topology + transition semantics
    // ------------------------------------------------------------------

    private static void StateMachine_Topology_ZeroWarnings_And_TransitionSemantics()
    {
        var ctx = new ActionAnimContext();
        var def = ActionSliceAnimGraph.BuildStateMachine(ctx);

        Check(def.Name == ActionSliceAnimContract.MachineName, "FSM name mismatch: " + def.Name);
        Check(def.InitialState == ActionAnimState.Idle, "FSM initial state must be Idle");
        Check(def.States.Length == 4, $"FSM must declare exactly 4 states, got {def.States.Length}");

        var topo = def.ValidateTopology();
        Check(topo.IsValid, "FSM topology must be valid");
        Check(topo.UnreachableStates.Length == 0, "FSM must have no unreachable states");
        Check(topo.DeadEndStates.Length == 0, "FSM must have no dead-end states");
        Check(topo.Warnings.Length == 0, $"FSM topology warnings must be 0, got: {string.Join(" | ", topo.Warnings)}");

        bool anyToAirborne = false;
        bool exitLandToIdle = false;
        int explicitTransitions = 0;
        AnimTransitionDefinition<ActionAnimState> landExit = null;
        foreach (var t in def.Transitions)
        {
            if (t.Kind == AnimTransitionKind.AnyTransition && t.To == ActionAnimState.Airborne)
                anyToAirborne = true;
            if (t.Kind == AnimTransitionKind.ExitTransition && t.From == ActionAnimState.Land && t.To == ActionAnimState.Idle)
            {
                exitLandToIdle = true;
                landExit = t;
            }
            if (t.Kind == AnimTransitionKind.Transition) explicitTransitions++;
        }
        Check(anyToAirborne, "FSM must declare AnyTransition -> Airborne");
        Check(exitLandToIdle && landExit != null, "FSM must declare ExitTransition Land -> Idle");
        Check(MathF.Abs(landExit.ExitNormalizedTime - 0.75f) < 1e-5f, "Land exit normalized time must be 0.75");
        Check(explicitTransitions == 4, $"FSM must declare 4 explicit transitions, got {explicitTransitions}");

        var inst = new AnimStateMachineInstance<ActionAnimState>(def);
        Check(inst.IsInState(ActionAnimState.Idle) && inst.CurrentStateName == "Idle", "instance must start in Idle");

        // Idle -> Locomotion when Moving.
        ctx.Moving = true;
        Check(inst.Update(0.016f) && inst.IsInState(ActionAnimState.Locomotion), "Idle -> Locomotion on Moving");
        Check(inst.LastFromStateName == "Idle" && inst.LastToStateName == "Locomotion", "Idle->Locomotion names");
        Check(inst.LastTransitionKind == "transition", "Idle->Locomotion kind");

        // Locomotion -> Idle when not moving.
        ctx.Moving = false;
        Check(inst.Update(0.016f) && inst.IsInState(ActionAnimState.Idle), "Locomotion -> Idle on !Moving");

        // AnyTransition priority 30 (Airborne) beats Transition priority 10 (Idle -> Locomotion) in the same frame.
        ctx.Moving = true;
        ctx.Grounded = false;
        Check(inst.Update(0.016f) && inst.IsInState(ActionAnimState.Airborne), "AnyTransition -> Airborne must win over Idle->Locomotion");
        Check(inst.LastTransitionKind == "any" && inst.LastFromStateName == "Idle" && inst.LastToStateName == "Airborne", "Airborne any-transition record");

        // Airborne is sticky while airborne (AnyTransition cannot self-transition; no grounded condition met).
        ctx.Moving = false;
        Check(!inst.Update(0.05f) && inst.IsInState(ActionAnimState.Airborne), "must stay Airborne while !Grounded");
        Check(!inst.Update(0.05f) && inst.IsInState(ActionAnimState.Airborne), "Airborne must not self-transition");

        // Landing: Airborne -> Land.
        ctx.Grounded = true;
        Check(inst.Update(0.016f) && inst.IsInState(ActionAnimState.Land), "Airborne -> Land on Grounded");
        Check(inst.LastFromStateName == "Airborne" && inst.LastToStateName == "Land", "Airborne->Land names");

        // Land holds until exitNormalizedTime (0.75 of 0.22s = 0.165s), then ExitTransition -> Idle.
        Check(MathF.Abs(inst.CurrentStateDuration - ActionSliceAnimContract.LandDuration) < 1e-5f, "Land duration mismatch");
        Check(!inst.Update(0.10f) && inst.IsInState(ActionAnimState.Land), "Land must hold before 0.75 normalized");
        Check(inst.CurrentStateNormalizedTime > 0.4f && inst.CurrentStateNormalizedTime < 0.75f,
            $"Land normalized time unexpected: {inst.CurrentStateNormalizedTime}");
        Check(inst.Update(0.08f) && inst.IsInState(ActionAnimState.Idle), "Land ExitTransition must fire at >= 0.75 normalized");
        Check(inst.LastTransitionKind == "exit", "Land->Idle must be an exit transition");

        // Land -> Locomotion when the player is already moving again.
        ctx.Moving = false;
        ctx.Grounded = false;
        Check(inst.Update(0.016f) && inst.IsInState(ActionAnimState.Airborne), "re-enter Airborne");
        ctx.Grounded = true;
        Check(inst.Update(0.016f) && inst.IsInState(ActionAnimState.Land), "re-enter Land");
        ctx.Moving = true;
        Check(inst.Update(0.016f) && inst.IsInState(ActionAnimState.Locomotion), "Land -> Locomotion on Moving");
        Check(inst.LastFromStateName == "Land" && inst.LastToStateName == "Locomotion", "Land->Locomotion names");
        Check(inst.TransitionCount == 8, $"expected 8 transitions, got {inst.TransitionCount}");

        // State clip binding: Idle and Airborne attach the provided clips for Play-mode sampling.
        var idleClip = MakeClip("Idle", 1.2f);
        var jumpClip = MakeClip("Jump", 0.5f);
        var defWithClips = ActionSliceAnimGraph.BuildStateMachine(ctx, idleClip, jumpClip);
        Check(ReferenceEquals(defWithClips.GetStateClip(ActionAnimState.Idle), idleClip), "Idle state must bind idleClip");
        Check(ReferenceEquals(defWithClips.GetStateClip(ActionAnimState.Airborne), jumpClip), "Airborne state must bind jumpClip");
    }

    // ------------------------------------------------------------------
    // 2. BlendSpace1D: SyncMarkers, footstep events, DominantOnly, loop duration
    // ------------------------------------------------------------------

    private static void BlendSpace1D_SyncMarkers_DominantOnlyEvents_And_LoopDuration()
    {
        var walk = MakeRootRotationClip(ActionSliceAnimContract.WalkDuration, 0f);
        var run = MakeRootRotationClip(ActionSliceAnimContract.RunDuration, 40f * MathF.PI / 180f);
        ActionSliceAnimGraph.AssembleLocomotionClips(walk, run);

        Check(walk.Events != null && walk.Events.Length == 2, "Walk must carry exactly 2 footstep events");
        Check(run.Events != null && run.Events.Length == 2, "Run must carry exactly 2 footstep events");
        for (int i = 0; i < 2; ++i)
        {
            Check(walk.Events[i].Name == ActionSliceAnimContract.FootstepEventName, "Walk footstep event name");
            Check(run.Events[i].Name == ActionSliceAnimContract.FootstepEventName, "Run footstep event name");
            Check(MathF.Abs(walk.Events[i].Time - ActionSliceAnimContract.WalkFootstepTimes[i]) < 1e-5f, "Walk footstep time");
            Check(MathF.Abs(run.Events[i].Time - ActionSliceAnimContract.RunFootstepTimes[i]) < 1e-5f, "Run footstep time");
        }

        var bs = ActionSliceAnimGraph.CreateBlendSpace(walk, run);
        Check(bs.Count == 2, "BlendSpace must have 2 samples");
        Check(bs.EventFilterMode == EventFilterMode.DominantOnly, "BlendSpace must use DominantOnly event filter");
        Check(bs.Entries[0].Position == 0f && ReferenceEquals(bs.Entries[0].Clip, walk), "sample 0 = Walk at 0");
        Check(bs.Entries[1].Position == 1f && ReferenceEquals(bs.Entries[1].Clip, run), "sample 1 = Run at 1");
        var walkMarkers = bs.Entries[0].Markers;
        var runMarkers = bs.Entries[1].Markers;
        Check(walkMarkers != null && walkMarkers.Length == 2 && runMarkers != null && runMarkers.Length == 2, "sync markers must be attached to both samples");
        Check(walkMarkers[0].Name == ActionSliceAnimContract.LeftFootMarker && walkMarkers[1].Name == ActionSliceAnimContract.RightFootMarker, "walk sync marker names");
        Check(MathF.Abs(walkMarkers[0].Time - 0.25f) < 1e-5f && MathF.Abs(walkMarkers[1].Time - 0.75f) < 1e-5f, "walk sync marker times");
        Check(runMarkers[0].Name == ActionSliceAnimContract.LeftFootMarker && runMarkers[1].Name == ActionSliceAnimContract.RightFootMarker, "run sync marker names");
        Check(MathF.Abs(runMarkers[0].Time - 0.15f) < 1e-5f && MathF.Abs(runMarkers[1].Time - 0.45f) < 1e-5f, "run sync marker times");

        // Walk events: crossing 0.25 fires exactly one Footstep; quiet window fires none.
        var events = new List<AnimationEvent>(4);
        bs.CollectEvents(0f, 0.20f, 0.30f, events);
        Check(events.Count == 1 && events[0].Name == ActionSliceAnimContract.FootstepEventName && MathF.Abs(events[0].Time - 0.25f) < 1e-4f,
            $"walk footstep crossing mismatch: count={events.Count}");
        events.Clear();
        bs.CollectEvents(0f, 0.10f, 0.20f, events);
        Check(events.Count == 0, "walk quiet window must not emit footstep");
        events.Clear();
        bs.CollectEvents(0f, 0.70f, 0.80f, events);
        Check(events.Count == 1 && MathF.Abs(events[0].Time - 0.75f) < 1e-4f, "walk second footstep mismatch");

        // Run events: crossing normalized 0.25 (0.15s of 0.6s) fires one Footstep.
        events.Clear();
        bs.CollectEvents(1f, 0.20f, 0.30f, events);
        Check(events.Count == 1 && MathF.Abs(events[0].Time - 0.15f) < 1e-4f, $"run footstep crossing mismatch: count={events.Count}");

        // DominantOnly: at gait 0.25 (Walk leader, Run follower) crossing 0.25 normalized must emit Walk's event only (Run event at 0.15s/0.6s = 0.25 normalized would add a second one under All).
        events.Clear();
        bs.CollectEvents(0.25f, 0.20f, 0.30f, events);
        Check(events.Count == 1 && MathF.Abs(events[0].Time - 0.25f) < 1e-4f,
            $"DominantOnly must emit only the leader's event: count={events.Count}");

        // All mode would emit both (sanity check that the filter mode is what suppresses the follower).
        bs.EventFilterMode = EventFilterMode.All;
        events.Clear();
        bs.CollectEvents(0.25f, 0.20f, 0.30f, events);
        Check(events.Count == 2, $"All mode should emit leader + follower events, got {events.Count}");
        bs.EventFilterMode = EventFilterMode.DominantOnly;

        // Evaluate: pure Walk = 0 deg, pure Run = 40 deg, midpoint = 20 deg (root Z rotation).
        var skeleton = ActionSliceSkeleton.CreateReferenceSkeleton();
        int n = skeleton.JointCount;
        var dst = new JointLocalPose[n];
        var scratch = new PoseBuffer(n * 2);
        bs.Evaluate(skeleton, 0f, 0.25f, dst, scratch);
        Check(MathF.Abs(SignedAngleZ(dst[ActionSliceSkeleton.Root].Rotation)) < 1e-3f, "gait 0 must keep root at 0 deg");
        bs.Evaluate(skeleton, 1f, 0.25f, dst, scratch);
        Check(MathF.Abs(SignedAngleZ(dst[ActionSliceSkeleton.Root].Rotation) - 40f * MathF.PI / 180f) < 1e-3f,
            $"gait 1 root angle mismatch: {SignedAngleZ(dst[ActionSliceSkeleton.Root].Rotation)}");
        bs.Evaluate(skeleton, 0.5f, 0.25f, dst, scratch);
        Check(MathF.Abs(SignedAngleZ(dst[ActionSliceSkeleton.Root].Rotation) - 20f * MathF.PI / 180f) < 1e-2f,
            $"gait 0.5 root angle mismatch: {SignedAngleZ(dst[ActionSliceSkeleton.Root].Rotation)}");

        // Loop duration linear interpolation & sanitisation.
        Check(MathF.Abs(ActionSliceAnimGraph.ResolveLocomotionLoopDuration(0f) - 1.0f) < 1e-5f, "loop dur gait 0");
        Check(MathF.Abs(ActionSliceAnimGraph.ResolveLocomotionLoopDuration(1f) - 0.6f) < 1e-5f, "loop dur gait 1");
        Check(MathF.Abs(ActionSliceAnimGraph.ResolveLocomotionLoopDuration(0.5f) - 0.8f) < 1e-5f, "loop dur gait 0.5");
        Check(MathF.Abs(ActionSliceAnimGraph.ResolveLocomotionLoopDuration(float.NaN) - 1.0f) < 1e-5f, "loop dur NaN must clamp to gait 0");
        Check(MathF.Abs(ActionSliceAnimGraph.ResolveLocomotionLoopDuration(-5f) - 1.0f) < 1e-5f, "loop dur negative must clamp");
        Check(MathF.Abs(ActionSliceAnimGraph.ResolveLocomotionLoopDuration(7f) - 0.6f) < 1e-5f, "loop dur >1 must clamp");
    }

    // ------------------------------------------------------------------
    // 3. AnimPipelineRuntime: attack montage + dodge interrupt must-End + Inertializer + registry
    // ------------------------------------------------------------------

    private static void MontageRuntime_AttackDodgeInterrupt_FlushesHitboxEnd_And_Inertializer()
    {
        var skeleton = ActionSliceSkeleton.CreateReferenceSkeleton();
        var attackClip = MakeClip("AttackLight", ActionSliceAnimContract.AttackDuration);
        var dodgeClip = MakeClip("Dodge", ActionSliceAnimContract.DodgeDuration);
        var attack = ActionSliceAnimGraph.CreateAttackMontage(attackClip);
        var dodge = ActionSliceAnimGraph.CreateDodgeMontage(dodgeClip);

        // Serialized montage contract: sections, notify windows, blend times, non-looping, bound code clip.
        Check(attack.Name == ActionSliceAnimContract.AttackMontageName, "attack montage name");
        Check(attack.Sections.Length == 1 && attack.Sections[0].Name == "Attack" &&
              MathF.Abs(attack.Sections[0].StartTime) < 1e-6f && MathF.Abs(attack.Sections[0].EndTime - 0.6f) < 1e-5f,
            "attack montage section must span [0, 0.6]");
        Check(attack.NotifyStates.Length == 1 && attack.NotifyStates[0].Name == ActionSliceAnimContract.HitboxNotifyName &&
              MathF.Abs(attack.NotifyStates[0].StartTime - 0.12f) < 1e-5f && MathF.Abs(attack.NotifyStates[0].EndTime - 0.35f) < 1e-5f,
            "attack montage HitboxActive window must be [0.12, 0.35]");
        Check(MathF.Abs(attack.BlendIn - 0.05f) < 1e-5f && MathF.Abs(attack.BlendOut - 0.12f) < 1e-5f && !attack.Loop, "attack montage blend/loop");
        Check(ReferenceEquals(attack.GetCodeClip(), attackClip), "attack montage code clip binding");
        Check(dodge.Name == ActionSliceAnimContract.DodgeMontageName, "dodge montage name");
        Check(dodge.Sections.Length == 1 && dodge.Sections[0].Name == "Dodge" &&
              MathF.Abs(dodge.Sections[0].StartTime) < 1e-6f && MathF.Abs(dodge.Sections[0].EndTime - 0.45f) < 1e-5f,
            "dodge montage section must span [0, 0.45]");
        Check(dodge.NotifyStates.Length == 1 && dodge.NotifyStates[0].Name == ActionSliceAnimContract.InvulnerableNotifyName &&
              MathF.Abs(dodge.NotifyStates[0].StartTime - 0.05f) < 1e-5f && MathF.Abs(dodge.NotifyStates[0].EndTime - 0.30f) < 1e-5f,
            "dodge montage Invulnerable window must be [0.05, 0.30]");
        Check(MathF.Abs(dodge.BlendIn - 0.04f) < 1e-5f && MathF.Abs(dodge.BlendOut - 0.10f) < 1e-5f && !dodge.Loop, "dodge montage blend/loop");
        Check(ReferenceEquals(dodge.GetCodeClip(), dodgeClip), "dodge montage code clip binding");

        const string entityId = "action-test-hero-montage";
        var ctx = new ActionAnimContext();
        var def = ActionSliceAnimGraph.BuildStateMachine(ctx);
        var runtime = new AnimPipelineRuntime<ActionAnimState>(entityId, skeleton, def);

        // Notify callbacks mirroring the ActionAnimDriver contract (hitbox/invuln counters + SFX hooks).
        int activeHitboxes = 0, hitBegins = 0, hitEnds = 0, swingSfx = 0;
        int invBegins = 0, invEnds = 0, dodgeSfx = 0;
        runtime.Montage.SetNotifyCallbacks(
            name =>
            {
                if (name == ActionSliceAnimContract.HitboxNotifyName) { activeHitboxes++; hitBegins++; swingSfx++; }
                else if (name == ActionSliceAnimContract.InvulnerableNotifyName) { invBegins++; dodgeSfx++; }
            },
            (name, dt, progress) => { },
            name =>
            {
                if (name == ActionSliceAnimContract.HitboxNotifyName) { if (activeHitboxes > 0) activeHitboxes--; hitEnds++; }
                else if (name == ActionSliceAnimContract.InvulnerableNotifyName) { invEnds++; }
            });

        try
        {
            // Pipeline runtime registers a pull-based provider into AnimDebugRegistry; idle frames never build snapshots.
            Check(Array.IndexOf(AnimDebugRegistry.GetEntityIds(), entityId) >= 0, "pipeline runtime must register with AnimDebugRegistry");
            int buildsBefore = AnimDebugRegistry.SnapshotBuildCount;
            ctx.Grounded = true;
            ctx.Moving = false;
            runtime.Update(1f / 60f);
            runtime.Update(1f / 60f);
            Check(AnimDebugRegistry.SnapshotBuildCount == buildsBefore, "steady-state updates must not build debug snapshots");
            Check(runtime.StateMachine.IsInState(ActionAnimState.Idle) && runtime.StateMachine.CurrentStateName == "Idle", "runtime must start in Idle");
            Check(activeHitboxes == 0 && swingSfx == 0 && !runtime.Montage.IsPlaying, "clean initial runtime state");

            // Play AttackLight: slot accepts, inertializer requested for exactly 0.15s.
            Check(runtime.PlayMontage(attack, "Attack", 1f), "attack montage Play must be accepted");
            runtime.Inertializer.Request(ActionSliceAnimContract.InertialBlendSeconds);
            Check(runtime.Montage.IsPlaying && ReferenceEquals(runtime.Montage.CurrentMontage, attack), "AttackLight must be the active montage");
            Check(runtime.Montage.CurrentSectionName == "Attack", "attack section name");
            Check(runtime.Inertializer.HasPendingRequest, "Inertializer request must be pending until the next pipeline Update");

            // Advance to just before HitboxActive start (0.12s): still inactive.
            float t = 0f;
            while (t + 1f / 60f < ActionSliceAnimContract.AttackHitboxStart - 1e-3f)
            {
                runtime.Update(1f / 60f);
                t += 1f / 60f;
            }
            Check(activeHitboxes == 0 && hitBegins == 0 && swingSfx == 0,
                $"HitboxActive must not begin before 0.12s (t={t}, hitboxes={activeHitboxes})");
            Check(runtime.Montage.Weight > 0f, "attack montage weight must be positive while playing");
            Check(runtime.Inertializer.IsActive && MathF.Abs(runtime.Inertializer.Duration - 0.15f) < 1e-5f,
                $"Inertializer must run for the requested 0.15s, active={runtime.Inertializer.IsActive} dur={runtime.Inertializer.Duration} elapsed={runtime.Inertializer.Elapsed}");

            // Cross the HitboxActive start: Begin fires once, swing SFX plays once.
            runtime.Update(1f / 60f);
            t += 1f / 60f;
            Check(t >= ActionSliceAnimContract.AttackHitboxStart, "test walked past hitbox start");
            Check(activeHitboxes == 1 && hitBegins == 1 && hitEnds == 0,
                $"HitboxActive must be active after 0.12s: active={activeHitboxes} begin={hitBegins} end={hitEnds}");
            Check(runtime.Montage.ActiveNotifyStateCount == 1, $"ActiveNotifyStates mismatch: {runtime.Montage.ActiveNotifyStateCount}");
            Check(swingSfx == 1, $"swing SFX must fire on HitboxActive.Begin: sfx={swingSfx}");

            // On-demand debug snapshot reflects the live montage + notify state.
            Check(AnimDebugRegistry.TryGetSnapshot(entityId, out var snapBefore) &&
                  snapBefore.MachineName == ActionSliceAnimContract.MachineName &&
                  snapBefore.CurrentState == runtime.StateMachine.CurrentStateKey &&
                  snapBefore.MontageSlots.Count == 1 && snapBefore.MontageSlots[0].Montage == "AttackLight" &&
                  snapBefore.MontageSlots[0].ActiveNotifyStates == 1,
                "debug snapshot must expose AttackLight + 1 active notify state");
            Check(AnimDebugRegistry.SnapshotBuildCount == buildsBefore + 1, "snapshot build count must advance on demand only");

            // Dodge interrupts the attack mid-hitbox: HitboxActive.End must be flushed synchronously.
            Check(runtime.PlayMontage(dodge, "Dodge", 1f), "dodge montage Play must be accepted");
            runtime.Inertializer.Request(ActionSliceAnimContract.InertialBlendSeconds);
            Check(activeHitboxes == 0, $"dodge interrupt must leave 0 active hitboxes, got {activeHitboxes}");
            Check(hitEnds == 1, $"dodge interrupt must synchronously fire HitboxActive.End: ends={hitEnds}");
            Check(runtime.Montage.IsPlaying && ReferenceEquals(runtime.Montage.CurrentMontage, dodge) && runtime.Montage.CurrentSectionName == "Dodge",
                "Dodge montage must replace AttackLight");
            Check(runtime.Montage.ActiveNotifyStateCount == 0, "no notify state may remain active after interrupt (Dodge Invulnerable starts at 0.05s)");
            Check(runtime.Inertializer.HasPendingRequest, "dodge must re-request the 0.15s inertial blend");

            // Advance to dodge Invulnerable window [0.05, 0.30): begin fires, dodge SFX once.
            t = 0f;
            while (t + 1f / 60f < ActionSliceAnimContract.DodgeInvulnStart - 1e-3f)
            {
                runtime.Update(1f / 60f);
                t += 1f / 60f;
            }
            Check(invBegins == 0 && dodgeSfx == 0, "Invulnerable must not begin before 0.05s");
            runtime.Update(1f / 60f);
            t += 1f / 60f;
            Check(invBegins == 1 && dodgeSfx == 1 && runtime.Montage.ActiveNotifyStateCount == 1,
                $"Invulnerable must begin at 0.05s: beg={invBegins} sfx={dodgeSfx}");
            Check(runtime.Inertializer.IsActive && MathF.Abs(runtime.Inertializer.Duration - 0.15f) < 1e-5f,
                $"dodge inertializer must run for the requested 0.15s, active={runtime.Inertializer.IsActive} dur={runtime.Inertializer.Duration}");

            // Mid-window (dodge elapsed ~0.10s): Invulnerable stays active.
            while (t < ActionSliceAnimContract.DodgeInvulnStart + 0.05f)
            {
                runtime.Update(1f / 60f);
                t += 1f / 60f;
            }
            Check(invEnds == 0 && runtime.Montage.ActiveNotifyStateCount == 1, "Invulnerable must stay active inside [0.05, 0.30)");

            // Past 0.30s: Invulnerable.End fires exactly once.
            while (t < ActionSliceAnimContract.DodgeInvulnEnd + 0.02f)
            {
                runtime.Update(1f / 60f);
                t += 1f / 60f;
            }
            Check(invEnds == 1 && runtime.Montage.ActiveNotifyStateCount == 0, $"Invulnerable.End must fire after 0.30s: end={invEnds}");

            // Past the full 0.45s dodge: montage auto-finishes and weight returns to 0.
            while (t < ActionSliceAnimContract.DodgeDuration + 0.05f)
            {
                runtime.Update(1f / 60f);
                t += 1f / 60f;
            }
            Check(!runtime.Montage.IsPlaying && runtime.Montage.Weight == 0f, "dodge montage must finish and release weight");
            Check(activeHitboxes == 0 && runtime.Montage.ActiveNotifyStateCount == 0, "no notify state may leak after montage finish");
            Check(!runtime.Inertializer.IsActive, "inertializer must finish after the request window");
            Check(AnimDebugRegistry.TryGetSnapshot(entityId, out var snapAfter) &&
                  snapAfter.MontageSlots.Count == 1 && snapAfter.MontageSlots[0].ActiveNotifyStates == 0 && !snapAfter.MontageSlots[0].Active,
                "debug snapshot after dodge must show idle montage slot");

            // Uninterrupted attack pairs HitboxActive.Begin/End exactly once.
            int begins = hitBegins, ends = hitEnds;
            Check(runtime.PlayMontage(attack, "Attack", 1f), "second attack must be accepted");
            for (int i = 0; i < 60; ++i) runtime.Update(1f / 60f);
            Check(hitBegins == begins + 1 && hitEnds == ends + 1,
                $"uninterrupted attack must pair Begin/End once: +{hitBegins - begins}/+{hitEnds - ends}");
            Check(activeHitboxes == 0 && !runtime.Montage.IsPlaying, "uninterrupted attack must finish cleanly");

            // A dodge with no active attack never emits a stray HitboxActive.End.
            Check(runtime.PlayMontage(dodge, "Dodge", 1f), "standalone dodge must be accepted");
            for (int i = 0; i < 40; ++i) runtime.Update(1f / 60f);
            Check(hitEnds == ends + 1, "standalone dodge must not emit HitboxActive.End");
            Check(!runtime.Montage.IsPlaying && runtime.Montage.ActiveNotifyStateCount == 0, "standalone dodge must finish cleanly");
            Check(invBegins == 2 && invEnds == 2, $"second dodge must pair Invulnerable Begin/End: {invBegins}/{invEnds}");
        }
        finally
        {
            runtime.Dispose();
        }

        // Dispose must remove the provider by reference identity (never a same-id replacement).
        Check(Array.IndexOf(AnimDebugRegistry.GetEntityIds(), entityId) < 0, "Dispose must unregister the AnimDebugRegistry provider");
        Check(!AnimDebugRegistry.TryGetSnapshot(entityId, out _), "disposed runtime must no longer serve snapshots");
    }

    // ------------------------------------------------------------------
    // 4. BlendSpace locomotion footsteps across looped time (same math as the driver loop)
    // ------------------------------------------------------------------

    private static void BlendSpaceFootsteps_CycleCrossing_CountsWalkAndRun()
    {
        var skeleton = ActionSliceSkeleton.CreateReferenceSkeleton();
        var walk = MakeClip("Walk", ActionSliceAnimContract.WalkDuration);
        var run = MakeClip("Run", ActionSliceAnimContract.RunDuration);
        ActionSliceAnimGraph.AssembleLocomotionClips(walk, run);
        var bs = ActionSliceAnimGraph.CreateBlendSpace(walk, run);
        var events = new List<AnimationEvent>(8);
        var pose = new JointLocalPose[skeleton.JointCount];
        var scratch = new PoseBuffer(skeleton.JointCount * 2);
        bs.Evaluate(skeleton, 0f, 0f, pose, scratch);
        for (int j = 0; j < pose.Length; ++j)
            Check(float.IsFinite(pose[j].Translation.Y) && float.IsFinite(pose[j].Rotation.W), $"bind pose not finite at joint {j}");

        int CountFootsteps(float gait, float seconds, float dt)
        {
            float loop = ActionSliceAnimGraph.ResolveLocomotionLoopDuration(gait);
            float clock = 0f;
            int count = 0;
            int steps = (int)MathF.Round(seconds / dt);
            for (int i = 0; i < steps; ++i)
            {
                float prev = clock / loop;
                clock += dt;
                float curr = clock / loop;
                events.Clear();
                bs.CollectEvents(gait, prev, curr, events);
                for (int e = 0; e < events.Count; ++e)
                    if (events[e].Name == ActionSliceAnimContract.FootstepEventName) count++;
            }
            return count;
        }

        // Walk (1.0s loop, 2 footsteps per loop): 1.1s -> 2; 2.2s -> 4.
        int walk11 = CountFootsteps(0f, 1.1f, 1f / 60f);
        Check(walk11 == 2, $"walk 1.1s must emit 2 footsteps, got {walk11}");
        int walk22 = CountFootsteps(0f, 2.2f, 1f / 60f);
        Check(walk22 == 4, $"walk 2.2s must emit 4 footsteps, got {walk22}");

        // Run (0.6s loop, 2 footsteps per loop): 2.1s -> 7 (0.15, 0.45, 0.75, 1.05, 1.35, 1.65, 1.95).
        int run21 = CountFootsteps(1f, 2.1f, 1f / 60f);
        Check(run21 == 7, $"run 2.1s must emit 7 footsteps, got {run21}");

        // DominantOnly at gait 0.25 (Walk leader, Run at 0.25 normalized): still 2 footsteps per 1.0s-ish loop.
        int blend = CountFootsteps(0.25f, 1.1f, 1f / 60f);
        Check(blend == 2, $"gait 0.25 in 1.1s must emit 2 footsteps (leader Walk), got {blend}");

        // Footsteps produced at the sampling rate stay finite and un-scaled after large single steps.
        int coarse = CountFootsteps(0f, 1.1f, 0.11f);
        Check(coarse == 2, $"coarse 0.11s steps over 1.1s must still find 2 walk footsteps, got {coarse}");
    }

    // ------------------------------------------------------------------
    // 5. Component-Space TwoBoneIK on a 20-degree slope
    // ------------------------------------------------------------------

    private static void FootIk_20DegreeSlope_TwoBoneIK_ErrorUnderTolerance_And_UnreachableAdversarial()
    {
        var skeleton = ActionSliceSkeleton.CreateReferenceSkeleton();
        int n = skeleton.JointCount;
        Check(n == 9, "reference skeleton must have 9 joints");

        const float slopeDegrees = 20f;
        const float rad = slopeDegrees * MathF.PI / 180f;
        float tan = MathF.Tan(rad);
        // Capsule centre (model origin) at world (0, 0.85, 0) on the ramp plane y = -z * tan(20deg) (same tilt as Arena.scene).
        const float modelOriginY = 0.85f;
        // Facing across the slope (yaw 90deg): model +X (left) maps to world +Z (downhill), so left foot is lower than right.
        Vector3 leftWorld = new Vector3(0f, ActionSliceAnimContract.AnkleHeight, +0.14f);
        Vector3 rightWorld = new Vector3(0f, ActionSliceAnimContract.AnkleHeight, -0.14f);
        float leftSurfaceY = -leftWorld.Z * tan;
        float rightSurfaceY = -rightWorld.Z * tan;
        float leftTargetY = (leftSurfaceY + ActionSliceAnimContract.AnkleHeight) - modelOriginY;
        float rightTargetY = (rightSurfaceY + ActionSliceAnimContract.AnkleHeight) - modelOriginY;
        Check(MathF.Abs(leftTargetY - (-0.051f - 0.85f + 0.04f)) < 5e-3f, $"left target derivation sanity: {leftTargetY}");
        Check(rightTargetY > leftTargetY + 0.10f, "right foot target must be higher on the slope than left");

        Vector3 leftTarget = new(-0.14f, leftTargetY, 0f);
        Vector3 rightTarget = new(0.14f, rightTargetY, 0f);
        Vector3 pole = ActionSliceRig.KneePoleModelSpace;
        Check(pole.Z < -0.5f, "knee pole must point forward (-Z) in model space");

        var local = new JointLocalPose[n];
        AnimationSampler.FillBindPose(skeleton, local);
        var worlds = new Matrix4x4[n];
        var skins = new Matrix4x4[n];

        // Baseline without IK: ankle stays at bind height (-0.78) and misses the slope targets.
        var noIk = ActionSliceRig.EvaluatePoseWithFootIk(skeleton, local, worlds, skins, false, leftTarget, rightTarget, pole, 1f);
        Check(!noIk.IkApplied && !noIk.LeftSolved && !noIk.RightSolved, "IK disabled must not modify the pose");
        Check(AllFinite(skins), "non-IK skin matrices must be finite");
        float leftBaselineErr = Vector3.Distance(leftTarget, worlds[ActionSliceSkeleton.LeftFoot].Translation);
        float rightBaselineErr = Vector3.Distance(rightTarget, worlds[ActionSliceSkeleton.RightFoot].Translation);
        Check(leftBaselineErr > 0.05f && rightBaselineErr > 0.015f,
            $"baseline foot error unexpectedly small: {leftBaselineErr}/{rightBaselineErr}");

        // Adversarial: IK with a reachable-but-wrong root drop (0) leaves the lower foot unreachable (knee length 0.40+0.42=0.82).
        var unreachable = ActionSliceRig.EvaluatePoseWithFootIk(skeleton, local, worlds, skins, true, leftTarget, rightTarget, pole, 1f);
        Check(unreachable.IkApplied && unreachable.LeftSolved && unreachable.RightSolved, "IK must still solve (clamp) unreachable targets");
        Check(AllFinite(skins) && AllFinite(worlds), "unreachable IK must remain finite");
        Check(unreachable.LeftError > 0.05f, $"without root drop the lower foot must be clamped (error > 0.05), got {unreachable.LeftError}");
        Check(unreachable.RightError < 1e-3f, $"upper foot stays reachable without root drop: {unreachable.RightError}");
        CheckNearBoneLengths(skeleton, worlds, "unreachable");

        // Production path: root drop 0.10 (SlopeIkRootDrop in ActionPlayerController) applied to Root before the
        // single-pass EvaluateComponentSpace -> TwoBoneIK -> ComputeSkinMatricesFromComponentSpace -> both feet planted.
        const float rootDrop = 0.10f;
        var droppedLocal = new JointLocalPose[n];
        AnimationSampler.FillBindPose(skeleton, droppedLocal);
        var rootPose = droppedLocal[ActionSliceSkeleton.Root];
        droppedLocal[ActionSliceSkeleton.Root] = new JointLocalPose(
            new Vector3(rootPose.Translation.X, rootPose.Translation.Y - rootDrop, rootPose.Translation.Z),
            rootPose.Rotation, rootPose.Scale);
        var droppedWorlds = new Matrix4x4[n];
        var droppedSkins = new Matrix4x4[n];
        var planted = ActionSliceRig.EvaluatePoseWithFootIk(skeleton, droppedLocal, droppedWorlds, droppedSkins, true, leftTarget, rightTarget, pole, 1f);
        Check(planted.IkApplied && planted.LeftSolved && planted.RightSolved, "root-dropped IK must solve both legs");
        Check(float.IsFinite(planted.LeftError) && planted.LeftError < 1e-3f, $"left slope foot IK error must be < 1e-3, got {planted.LeftError}");
        Check(float.IsFinite(planted.RightError) && planted.RightError < 1e-3f, $"right slope foot IK error must be < 1e-3, got {planted.RightError}");
        float leftErr = Vector3.Distance(leftTarget, droppedWorlds[ActionSliceSkeleton.LeftFoot].Translation);
        float rightErr = Vector3.Distance(rightTarget, droppedWorlds[ActionSliceSkeleton.RightFoot].Translation);
        Check(leftErr < 1e-3f, $"left ankle target error too large: {leftErr}");
        Check(rightErr < 1e-3f, $"right ankle target error too large: {rightErr}");
        CheckNearBoneLengths(skeleton, droppedWorlds, "rootDropped");
        Check(AllFinite(droppedSkins) && AllFinite(droppedWorlds), "root-dropped IK matrices must be finite");
        // Upper body follows the dropped root while the ankles reach the slope targets.
        Check(droppedWorlds[ActionSliceSkeleton.Root].Translation.Y < worlds[ActionSliceSkeleton.Root].Translation.Y - 0.05f,
            "root drop must lower the pelvis");
        // Knees must bend forward (-Z) with the knee pole.
        Check(droppedWorlds[ActionSliceSkeleton.LeftLowerLeg].Translation.Z < -0.01f &&
              droppedWorlds[ActionSliceSkeleton.RightLowerLeg].Translation.Z < -0.01f,
            $"knees must bend toward the -Z pole: L={droppedWorlds[ActionSliceSkeleton.LeftLowerLeg].Translation} R={droppedWorlds[ActionSliceSkeleton.RightLowerLeg].Translation}");
        // Left (downhill) ankle is lower than the right ankle on the slope, within the same solver pass.
        Check(droppedWorlds[ActionSliceSkeleton.LeftFoot].Translation.Y < droppedWorlds[ActionSliceSkeleton.RightFoot].Translation.Y - 0.09f,
            $"downhill ankle must sit lower than uphill ankle: L={droppedWorlds[ActionSliceSkeleton.LeftFoot].Translation.Y} R={droppedWorlds[ActionSliceSkeleton.RightFoot].Translation.Y}");

        // Weight 0 disables the solve without touching the pose.
        var skip = ActionSliceRig.EvaluatePoseWithFootIk(skeleton, droppedLocal, new Matrix4x4[n], new Matrix4x4[n], true, leftTarget, rightTarget, pole, 0f);
        Check(!skip.IkApplied && !skip.LeftSolved && !skip.RightSolved, "weight 0 must skip IK");

        // SlopePointOnPlane helper agrees with the analytic ramp plane used above (heightOffset along normal).
        Vector3 p = ActionSliceRig.SlopePointOnPlane(0f, +0.14f, 0f, slopeDegrees);
        Check(MathF.Abs(p.Y - leftSurfaceY) < 1e-5f, $"SlopePointOnPlane mismatch: {p.Y} vs {leftSurfaceY}");
        Vector3 pOff = ActionSliceRig.SlopePointOnPlane(0f, +0.14f, 0f, slopeDegrees, 0.10f);
        Check(Vector3.Distance(pOff - p, new Vector3(0f, MathF.Cos(rad), MathF.Sin(rad)) * 0.10f) < 1e-5f,
            "SlopePointOnPlane heightOffset must advance along the plane normal");
    }

    private static void CheckNearBoneLengths(Skeleton skeleton, ReadOnlySpan<Matrix4x4> worlds, string label)
    {
        // Upper leg 0.40, lower leg 0.42 must be preserved by the IK solver.
        float lThigh = Vector3.Distance(worlds[ActionSliceSkeleton.LeftUpperLeg].Translation, worlds[ActionSliceSkeleton.LeftLowerLeg].Translation);
        float lShin = Vector3.Distance(worlds[ActionSliceSkeleton.LeftLowerLeg].Translation, worlds[ActionSliceSkeleton.LeftFoot].Translation);
        float rThigh = Vector3.Distance(worlds[ActionSliceSkeleton.RightUpperLeg].Translation, worlds[ActionSliceSkeleton.RightLowerLeg].Translation);
        float rShin = Vector3.Distance(worlds[ActionSliceSkeleton.RightLowerLeg].Translation, worlds[ActionSliceSkeleton.RightFoot].Translation);
        Check(MathF.Abs(lThigh - 0.40f) < 1e-3f && MathF.Abs(lShin - 0.42f) < 1e-3f, $"{label}: left bone lengths changed ({lThigh}/{lShin})");
        Check(MathF.Abs(rThigh - 0.40f) < 1e-3f && MathF.Abs(rShin - 0.42f) < 1e-3f, $"{label}: right bone lengths changed ({rThigh}/{rShin})");
    }

    // ------------------------------------------------------------------
    // 6. Additive gameplay input channels + legacy snapshot constructors
    // ------------------------------------------------------------------

    private static void GameInput_AdditiveChannels_ShiftJkEscape_And_LegacySnapshotCtors()
    {
        // Legacy constructors keep their positional meaning; new fields default to neutral.
        var two = new PlayerInputSnapshot(7, new ButtonState(true, true, false));
        Check(two.Update == 7 && two.MoveForward == new ButtonState(true, true, false), "2-arg snapshot forward");
        Check(two.MoveBackward == default && two.MoveLeft == default && two.MoveRight == default && two.Jump == default, "2-arg snapshot neutral movement");
        Check(two.Sprint == default && two.PrimaryAttack == default && two.Dodge == default && two.PausePressed == default, "2-arg snapshot neutral action channels");
        var six = new PlayerInputSnapshot(8, default, default, default, default, new ButtonState(false, true, false));
        Check(six.Update == 8 && six.Jump == new ButtonState(false, true, false), "6-arg snapshot jump");
        Check(six.Sprint == default && six.PrimaryAttack == default && six.Dodge == default && six.PausePressed == default, "6-arg snapshot neutral action channels");

        const int device = 1;
        var counts = new Dictionary<int, uint>
        {
            ['W'] = 0, [340] = 0, [344] = 0, ['J'] = 0, ['K'] = 0, [256] = 0,
        };
        var input = new GameInput(device, 'W', -1, -1, -1, -1, 340, 344, 'J', 'K', 256);
        Func<int, int, uint> reader = (src, ctrl) =>
        {
            Check(src == device, "additive input source mismatch");
            Check(counts.ContainsKey(ctrl), $"unexpected control code read: {ctrl}");
            return counts[ctrl];
        };
        input.RouteTo(reader);

        // Left Shift down = Sprint Pressed+Held; other controls untouched.
        counts[340] = 1;
        var s1 = input.BeginUpdate(.016).Input;
        Check(s1.Sprint == new ButtonState(true, true, false), $"left shift sprint mismatch: {s1.Sprint}");
        Check(s1.MoveForward == default && s1.PrimaryAttack == default && s1.Dodge == default && s1.PausePressed == default,
            "shift must not leak into other channels");

        // Pressing Right Shift while Left Shift is held keeps Sprint held without a fresh Pressed edge.
        counts[344] = 1;
        var s2 = input.BeginUpdate(.016).Input;
        Check(s2.Sprint == new ButtonState(false, true, false), $"second shift during hold must not re-press: {s2.Sprint}");

        // Releasing Left Shift while Right Shift is held: still held, no Released edge.
        counts[340] = 2;
        var s3 = input.BeginUpdate(.016).Input;
        Check(s3.Sprint == new ButtonState(false, true, false), $"one shift released while other held: {s3.Sprint}");

        // Releasing the last Shift: Released edge once.
        counts[344] = 2;
        var s4 = input.BeginUpdate(.016).Input;
        Check(s4.Sprint == new ButtonState(false, false, true), $"last shift release edge: {s4.Sprint}");
        var s5 = input.BeginUpdate(.016).Input;
        Check(s5.Sprint == default, "shift release edge must not replay");

        // Right Shift alone also drives Sprint.
        counts[344] = 3;
        var s6 = input.BeginUpdate(.016).Input;
        Check(s6.Sprint == new ButtonState(true, true, false), $"right shift sprint mismatch: {s6.Sprint}");

        // J (attack) short press, K (dodge) held, Escape (pause) short press are independent channels.
        counts['J'] = 2;
        counts['K'] = 1;
        counts[256] = 2;
        var s7 = input.BeginUpdate(.016).Input;
        Check(s7.PrimaryAttack == new ButtonState(true, false, true), $"J attack edge mismatch: {s7.PrimaryAttack}");
        Check(s7.Dodge == new ButtonState(true, true, false), $"K dodge held mismatch: {s7.Dodge}");
        Check(s7.PausePressed == new ButtonState(true, false, true), $"Escape pause edge mismatch: {s7.PausePressed}");
        Check(s7.Sprint == new ButtonState(false, true, false), "sprint must persist across other channels' frame");

        var s8 = input.BeginUpdate(.016).Input;
        Check(s8.PrimaryAttack == default && s8.PausePressed == default, "short press edges must not replay");
        Check(s8.Dodge == new ButtonState(false, true, false), "dodge held must persist");

        // Holding Shift + releasing K then revoking the route: every held channel reports Released once.
        counts['K'] = 2;
        var s9 = input.BeginUpdate(.016).Input;
        Check(s9.Sprint == new ButtonState(false, true, false) && s9.Dodge == new ButtonState(false, false, true), "pre-revoke edges");
        input.RouteTo(null);
        var s10 = input.BeginUpdate(.016).Input;
        Check(s10.Sprint == new ButtonState(false, false, true), $"route revoke must release held Sprint: {s10.Sprint}");
        Check(s10.PrimaryAttack == default && s10.Dodge == default && s10.PausePressed == default, "route revoke must not invent action edges");
        var s11 = input.BeginUpdate(.016).Input;
        Check(s11.Sprint == default && s11.PrimaryAttack == default && s11.Dodge == default && s11.PausePressed == default,
            "revoked route must stay neutral");

        // Re-routing while Right Shift + K are still down: high-water cursors wait for a fresh press.
        counts[344] = 4; // K released, Shift still down (count 3 = down)
        counts['K'] = 2;
        input.RouteTo(reader);
        var s12 = input.BeginUpdate(.016).Input;
        Check(s12.Sprint == default, $"held Shift after re-route must wait for release: {s12.Sprint}");
        Check(s12.PrimaryAttack == default && s12.Dodge == default && s12.PausePressed == default, "re-route must not fire actions");
        counts[344] = 5; // release then fresh press
        var s13 = input.BeginUpdate(.016).Input;
        Check(s13.Sprint == new ButtonState(true, true, false), $"fresh Shift press after re-route: {s13.Sprint}");
        counts['K'] = 3; // fresh K press
        var s14 = input.BeginUpdate(.016).Input;
        Check(s14.Dodge == new ButtonState(true, true, false), $"fresh K press after re-route: {s14.Dodge}");

        // Forward/backward etc. still work on the same 11-channel input.
        counts['W'] = 1;
        var s15 = input.BeginUpdate(.016).Input;
        Check(s15.MoveForward == new ButtonState(true, true, false), $"W forward mismatch: {s15.MoveForward}");
    }

    // ------------------------------------------------------------------
    // 7. INPUT-01a: ActionSliceInputMap default mapping & runtime rebind round-trip (J->U, Escape->P)
    // ------------------------------------------------------------------

    private static void ActionSliceInputMap_DefaultAndRebindRoundTrip()
    {
        var map = ActionSliceInputMap.CreateDefault();
        Check(map.Validate(out string err), "ActionSliceInputMap default invalid: " + err);
        Check(map.Find(ActionSliceInputMap.Move)?.Kind == InputActionKind.Axis2D, "Move must be Axis2D");
        Check(map.Find(ActionSliceInputMap.Attack)?.Bindings.Count == 2, "Attack must have J + MouseLeft");
        Check(map.Find(ActionSliceInputMap.Dodge)?.Bindings.Count == 2, "Dodge must have K + MouseRight");
        Check(map.Find(ActionSliceInputMap.Pause)?.Bindings.Count == 1, "Pause must have Escape");

        var counts = new Dictionary<(int Src, int Code), uint>();
        void Press(int src, int code) => counts[(src, code)] = (counts.TryGetValue((src, code), out uint v) ? v : 0u) + 1u;
        uint Reader(int src, int code) => counts.TryGetValue((src, code), out uint v) ? v : 0u;

        var gi = new GameInput((int)InputDeviceKind.Keyboard, InputKeys.W);
        gi.SetActionMap(map);
        gi.RouteTo(Reader);

        // Default J fires Attack, MouseRight fires Dodge, Escape fires Pause.
        Press(1, InputKeys.J); Press(1, InputKeys.J);
        Press(2, InputMouseButtons.Right); Press(2, InputMouseButtons.Right);
        Press(1, InputKeys.Escape); Press(1, InputKeys.Escape);
        var a0 = gi.BeginUpdate(0.016).Actions;
        Check(a0.GetButton(ActionSliceInputMap.Attack).Pressed, "Default J must fire Attack");
        Check(a0.GetButton(ActionSliceInputMap.Dodge).Pressed, "Default MouseRight must fire Dodge");
        Check(a0.GetButton(ActionSliceInputMap.Pause).Pressed, "Default Escape must fire Pause");

        // Rebind Attack[0] J -> U and Pause[0] Escape -> P, verify old keys stop firing and new keys fire.
        Check(gi.TryRebind(ActionSliceInputMap.Attack, 0, InputBinding.Key(InputKeys.U), out _), "Rebind Attack J->U");
        Check(gi.TryRebind(ActionSliceInputMap.Pause, 0, InputBinding.Key(InputKeys.P), out _), "Rebind Pause Esc->P");

        Press(1, InputKeys.J); Press(1, InputKeys.J);
        Press(1, InputKeys.Escape); Press(1, InputKeys.Escape);
        var a1 = gi.BeginUpdate(0.016).Actions;
        Check(!a1.GetButton(ActionSliceInputMap.Attack).Pressed, "Old J must not fire after rebind to U");
        Check(!a1.GetButton(ActionSliceInputMap.Pause).Pressed, "Old Escape must not fire after rebind to P");

        Press(1, InputKeys.U); Press(1, InputKeys.U);
        Press(1, InputKeys.P); Press(1, InputKeys.P);
        var a2 = gi.BeginUpdate(0.016).Actions;
        Check(a2.GetButton(ActionSliceInputMap.Attack).Pressed, "Rebound U must fire Attack");
        Check(a2.GetButton(ActionSliceInputMap.Pause).Pressed, "Rebound P must fire Pause");
    }
}

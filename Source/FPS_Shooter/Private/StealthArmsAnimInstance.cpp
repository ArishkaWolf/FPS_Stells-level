#include "StealthArmsAnimInstance.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "AnimationRuntime.h"
#include "StealthCharacter.h"
#include "TwoBoneIK.h"

namespace
{
	class FStealthArmsProxy : public FAnimInstanceProxy
	{
	public:
		explicit FStealthArmsProxy(UAnimInstance* Instance) : FAnimInstanceProxy(Instance) {}

		virtual void PreUpdate(UAnimInstance* Instance, float DeltaSeconds) override
		{
			FAnimInstanceProxy::PreUpdate(Instance, DeltaSeconds);
			// Read actors only on the game thread; pose evaluation can run on a worker thread.
			if (const AStealthCharacter* Player = Cast<AStealthCharacter>(Instance->TryGetPawnOwner()))
			{
				Idle = Player->GetArmsIdleAnimation();
				Run = Player->GetArmsRunAnimation();
				Fire = Player->GetArmsFireAnimation();
				Aim = Player->GetAimAlpha();
				ShotAge = Player->GetShotAnimationAge();
				bReloading = Player->IsReloading();
				bHealing = Player->IsHealing();
				if (bHealing) { Heal = Player->GetHealingProgress(); }
				HealWeight = FMath::FInterpTo(HealWeight, bHealing ? 1.0f : 0.0f, DeltaSeconds, 18.0f);
				if (bReloading)
				{
					// Keep the last contact point while blending out a cancelled reload.
					Reload = Player->GetReloadProgress();
					MagazineGrip = Player->GetMagazineGripLocation();
				}
				ReloadWeight = FMath::FInterpTo(ReloadWeight, bReloading ? 1.0f : 0.0f, DeltaSeconds, 14.0f);
				WeaponInHand = Player->GetWeaponInHand();
				RestGrip = Player->GetRestGrip();
				ArmsInView = Instance->GetSkelMeshComponent()->GetRelativeTransform();
				Foregrip = Player->GetForegripLocation();
				const float Speed = Player->GetVelocity().Size2D();
				const float MoveWeight = FMath::Clamp(Speed / 180.0f, 0.0f, 1.0f);
				const float TargetRunWeight = MoveWeight * (Player->bIsCrouched ? 0.25f : 1.0f)
					* FMath::Lerp(1.0f, 0.08f, Aim) * (bReloading || bHealing ? 0.0f : 1.0f);
				RunWeight = FMath::FInterpTo(RunWeight, TargetRunWeight, DeltaSeconds, 9.0f);
				IdleTime += DeltaSeconds * FMath::Lerp(1.0f, 0.45f, Aim);
				RunTime += DeltaSeconds * FMath::Clamp(Speed / 350.0f, 0.35f, 1.6f);
			}
		}

		virtual bool Evaluate(FPoseContext& Output) override
		{
			Output.ResetToRefPose();
			if (!Idle)
			{
				return true;
			}
			FAnimationPoseData OutputData(Output);
			Idle->GetAnimationPose(OutputData, FAnimExtractContext(static_cast<double>(FMath::Fmod(IdleTime, Idle->GetPlayLength())), false));
			if (Run && RunWeight > KINDA_SMALL_NUMBER)
			{
				FPoseContext RunPose(Output);
				FAnimationPoseData RunData(RunPose);
				Run->GetAnimationPose(RunData, FAnimExtractContext(static_cast<double>(FMath::Fmod(RunTime, Run->GetPlayLength())), false));
				FAnimationRuntime::BlendTwoPosesTogether(OutputData, RunData, 1.0f - RunWeight, OutputData);
			}
			if (Fire && !bReloading && ShotAge < Fire->GetPlayLength())
			{
				FPoseContext FirePose(Output);
				FAnimationPoseData FireData(FirePose);
				Fire->GetAnimationPose(FireData, FAnimExtractContext(static_cast<double>(ShotAge), false));
				const float FireWeight = FMath::Clamp(ShotAge / 0.025f, 0.0f, 1.0f)
					* FMath::Clamp((Fire->GetPlayLength() - ShotAge) / 0.09f, 0.0f, 1.0f);
				FAnimationRuntime::BlendTwoPosesTogether(OutputData, FireData, 1.0f - .32f * FireWeight, OutputData);
			}
			SolveArms(Output);
			Output.Pose.NormalizeRotations();
			return true;
		}

	private:
		UAnimSequence* Idle = nullptr;
		UAnimSequence* Run = nullptr;
		UAnimSequence* Fire = nullptr;
		float IdleTime = 0.0f;
		float RunTime = 0.0f;
		float RunWeight = 0.0f;
		float Aim = 0.0f;
		float ShotAge = BIG_NUMBER;
		float Reload = 0.0f;
		float ReloadWeight = 0.0f;
		float Heal = 0.0f;
		float HealWeight = 0.0f;
		bool bReloading = false;
		bool bHealing = false;
		FTransform WeaponInHand;
		FTransform RestGrip;
		FTransform ArmsInView;
		FVector MagazineGrip = FVector::ZeroVector;
		FVector Foregrip;

		void SolveArms(FPoseContext& Output) const
		{
			const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
			const auto Index = [&Bones](FName Name)
			{
				return Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(Bones.GetReferenceSkeleton().FindBoneIndex(Name)));
			};
			const auto Spine = Index(TEXT("spine_05"));
			const auto Left = Index(TEXT("hand_l")), Right = Index(TEXT("hand_r"));
			const auto LUpper = Index(TEXT("upperarm_l")), RUpper = Index(TEXT("upperarm_r"));
			const auto LLower = Index(TEXT("lowerarm_l")), RLower = Index(TEXT("lowerarm_r"));
			if (Spine == INDEX_NONE || Left == INDEX_NONE || Right == INDEX_NONE || LUpper == INDEX_NONE ||
				RUpper == INDEX_NONE || LLower == INDEX_NONE || RLower == INDEX_NONE) { return; }

			FCSPose<FCompactPose> Pose;
			Pose.InitPose(Output.Pose);
			// Use this frame's grip for both arms. Never chase last frame's animated socket.
			const FTransform RawRight = Pose.GetComponentSpaceTransform(Right);
			FTransform Grip;
			Grip.Blend(RawRight, RestGrip, FMath::Max3(Aim, ReloadWeight, HealWeight));
			const FTransform Rifle = WeaponInHand * Grip;
			const FVector Support = Rifle.TransformPosition(Foregrip);
			const FVector Side = Rifle.GetUnitAxis(EAxis::X);
			const float Contact = FMath::SmoothStep(.03f, .20f, Reload)
				* (1.f - FMath::SmoothStep(.78f, .98f, Reload)) * ReloadWeight;
			const double Arc = FMath::Sin(PI * Contact);
			FVector Target = FMath::Lerp(Support, Rifle.TransformPosition(MagazineGrip), Contact)
				+ Rifle.TransformVectorNoScale(FVector(5, 0, -6)) * Arc;
			const float Treatment = HealWeight * FMath::SmoothStep(0.f, .23f, Heal)
				* (1.f - FMath::SmoothStep(.75f, 1.f, Heal));
			const float Apply = FMath::SmoothStep(.24f, .45f, Heal) * (1.f - FMath::SmoothStep(.66f, .85f, Heal));
			const FVector Pouch = FMath::Lerp(FVector(34, -14, -32), FVector(46, -12, -18), Apply);
			Target = FMath::Lerp(Target, ArmsInView.InverseTransformPosition(Pouch), Treatment);
			const FQuat WristTurn(Side, FMath::DegreesToRadians(9.f) * Contact);
			FQuat Wrist = WristTurn * Pose.GetComponentSpaceTransform(Left).GetRotation();
			if (Treatment > KINDA_SMALL_NUMBER)
			{
				// Face the palm into the frame independently of the lowered rifle.
				const FVector Reach = ArmsInView.InverseTransformVectorNoScale(FVector(.78, .43, .46).GetSafeNormal());
				const FQuat Turn = FQuat::FindBetweenNormals(Wrist.GetAxisX(), Reach);
				Wrist = FQuat::Slerp(FQuat::Identity, Turn, Treatment) * Wrist;
			}

			// The rifle can roll and lift independently of the shoulders. Keep both sleeve
			// openings below the camera frustum, including midway between hip and ADS.
			FTransform Chest = Pose.GetComponentSpaceTransform(Spine);
			Chest.SetLocation(ArmsInView.InverseTransformPosition(FVector(3, -9, -27)));
			Chest.SetRotation(ArmsInView.GetRotation().Inverse() * Chest.GetRotation());
			const FBoneTransform ChestBone(Spine, Chest);
			Pose.LocalBlendCSBoneTransforms(MakeArrayView(&ChestBone, 1), 1.f);
			FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(Pose, Output.Pose);
			Pose.InitPose(Output.Pose);

			TArray<FBoneTransform, TInlineAllocator<6>> Solved;
			const auto Solve = [&](FCompactPoseBoneIndex UpperIndex, FCompactPoseBoneIndex LowerIndex,
				FCompactPoseBoneIndex HandIndex, const FVector& Goal, const FQuat& Rotation, double Sign)
			{
				FTransform Upper = Pose.GetComponentSpaceTransform(UpperIndex);
				FTransform Lower = Pose.GetComponentSpaceTransform(LowerIndex);
				FTransform Hand = Pose.GetComponentSpaceTransform(HandIndex);
				const FVector Pole = Upper.GetLocation() + ArmsInView.InverseTransformVectorNoScale(FVector(-8, Sign * 32, -52));
				AnimationCore::SolveTwoBoneIK(Upper, Lower, Hand, Pole, Goal, false, 1., 1.);
				Hand.SetRotation(Rotation);
				Solved.Emplace(UpperIndex, Upper);
				Solved.Emplace(LowerIndex, Lower);
				Solved.Emplace(HandIndex, Hand);
			};
			Solve(LUpper, LLower, Left, Target, Wrist, -1.);
			Solve(RUpper, RLower, Right, Grip.GetLocation(), Grip.GetRotation(), 1.);
			Solved.Sort([](const FBoneTransform& A, const FBoneTransform& B) { return A.BoneIndex < B.BoneIndex; });
			Pose.LocalBlendCSBoneTransforms(Solved, 1.f);
			FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(Pose, Output.Pose);
		}
	};
}

FAnimInstanceProxy* UStealthArmsAnimInstance::CreateAnimInstanceProxy()
{
	return new FStealthArmsProxy(this);
}

void UStealthArmsAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy)
{
	delete InProxy;
}

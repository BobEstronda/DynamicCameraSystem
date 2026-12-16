// Fill out your copyright notice in the Description page of Project Settings.


#include "Behaviors/CameraBehavior_Default.h"
#include "DynamicCameraMath.h"

#include "DrawDebugHelpers.h"

#if ENABLE_DRAW_DEBUG
#include "Engine/EngineTypes.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarDebugDefaultPivot(
	TEXT("dc.DebugPivot"),
	0,
	TEXT("Draw the camera pivot, target pivot and movement radius. 0 = off, 1 = on."),
	ECVF_Cheat);
#endif

void UCameraBehavior_Default::OnActivated(const FCameraContext& Context)
{
	TargetPivotOffset = FVector::ZeroVector;
	CurrentPivotOffset = FVector::ZeroVector;
	bFOVInitialised = false;

	CalcDistance();
}

void UCameraBehavior_Default::Evaluate(const FCameraContext& Context, float DeltaTime, FMinimalViewInfo& InOutView)
{
	Look(Context, DeltaTime, InOutView.Rotation);
	ApplyZoom(DeltaTime, InOutView);
	Move(Context, DeltaTime, InOutView.Rotation, InOutView.Location);
}

void UCameraBehavior_Default::CalcDistance()
{
	TargetDistance = bZoom ? FMath::Clamp(DefaultDistance, MinDistance, FMath::Max(MinDistance, MaxDistance)) : DefaultDistance;

	CurrentDistance = TargetDistance;
}

void UCameraBehavior_Default::Look(const FCameraContext& Context, const float DeltaTime, FRotator& OutRotation)
{
	const FRotator AnchorRotation = Context.AnchorTransform.Rotator();
	const float AnchorYaw = FRotator::NormalizeAxis(AnchorRotation.Yaw);
	const float AnchorPitch = FRotator::NormalizeAxis(AnchorRotation.Pitch);

	// YawLimit is relative to the anchor direction (a room camera can face any way); the pitch limits are world pitch.
	const bool bClampYaw = YawLimit > 0.f && YawLimit < 180.f;
	const bool bClampPitch = MinPitch < -0.f || MaxPitch > 1.f;

	FRotator Rotation = AnchorRotation;
	if (bUseControlRotation)
	{
		if (const APlayerController* PC = Context.PlayerController.Get())
		{
			Rotation = PC->GetControlRotation();
		}
	}
	else
	{
		const FVector2D Look = ConsumeLookInput();

		// Zoomed in (narrow FOV), the same drag turns less, so the scene keeps moving with the mouse.
		const float FOVScale = GetLookScale();

		TargetYaw = TargetYaw + Look.X * LookSensitivity * FOVScale;
		TargetPitch = TargetPitch + -1.f * Look.Y * LookSensitivity * FOVScale;

		// Clamp the targets too, so dragging past a limit does not pile up input that must be undone first.
		if (bClampYaw)
		{
			TargetYaw = FMath::Clamp(TargetYaw, -YawLimit, YawLimit);
		}
		if (bClampPitch)
		{
			const float MinOffset = MinPitch - AnchorPitch;
			TargetPitch = FMath::Clamp(TargetPitch, MinOffset, FMath::Max(MinOffset, MaxPitch - AnchorPitch));
		}

		CurrentYaw = DynamicCameraMath::SmoothTo(CurrentYaw, TargetYaw, DeltaTime, LookInterpSpeed);
		CurrentPitch = DynamicCameraMath::SmoothTo(CurrentPitch, TargetPitch, DeltaTime, LookInterpSpeed);

		Rotation = FRotator(AnchorPitch + CurrentPitch, AnchorYaw + CurrentYaw, 0.f);
	}

	if (bClampYaw)
	{
		const float YawOffset = FRotator::NormalizeAxis(Rotation.Yaw - AnchorYaw);
		Rotation.Yaw = AnchorYaw + FMath::Clamp(YawOffset, -YawLimit, YawLimit);
	}

	if (bClampPitch)
	{
		Rotation.Pitch = FMath::Clamp(FRotator::NormalizeAxis(Rotation.Pitch), MinPitch, MaxPitch);
	}

	OutRotation = Rotation;
}

void UCameraBehavior_Default::Move(const FCameraContext& Context, const float DeltaTime, FRotator& ViewRotation, FVector& OutLocation)
{
	if (bMove)
	{
		const FVector2D Move = GetMoveInput();

		if (!Move.IsNearlyZero())
		{
			const float BaseYaw = bUseCameraRotation ? ViewRotation.Yaw : Context.AnchorTransform.Rotator().Yaw;

			const FRotationMatrix YawMatrix(FRotator(0.f, BaseYaw, 0.f));
			const FVector Forward = YawMatrix.GetUnitAxis(EAxis::X);
			const FVector Right = YawMatrix.GetUnitAxis(EAxis::Y);

			const FVector Direction = (Forward * Move.Y + Right * Move.X).GetClampedToMaxSize(1.f);

			FVector NewOffset = TargetPivotOffset + Direction * MoveSpeed * DeltaTime;
			if (MaxMoveRadius > 0.f && NewOffset.SizeSquared() > FMath::Square(MaxMoveRadius))
			{
				NewOffset = NewOffset.GetSafeNormal() * MaxMoveRadius;
			}
			TargetPivotOffset = NewOffset;
		}
	}
	else
	{
		TargetPivotOffset = FVector::ZeroVector;
	}

	CurrentPivotOffset = (MoveInterpSpeed > 0.f)
		? FMath::VInterpTo(CurrentPivotOffset, TargetPivotOffset, DeltaTime, MoveInterpSpeed)
		: TargetPivotOffset;

	const FVector Pivot = Context.AnchorTransform.GetLocation() + CurrentPivotOffset;

	const float BackDistance = bOrthographic ? DefaultDistance : CurrentDistance;

	OutLocation = Pivot - ViewRotation.Vector() * BackDistance;

#if ENABLE_DRAW_DEBUG
	if (Context.World && CVarDebugDefaultPivot.GetValueOnGameThread() != 0)
	{
		// Verde: pivô que a câmera usa neste frame, depois da interpolação.
		DrawDebugSphere(
			Context.World, Pivot, 12.f, 12, FColor::Green,
			false, -1.f, SDPG_Foreground, 1.f);

		const FVector Anchor = Context.AnchorTransform.GetLocation();

		// Amarelo: destino e distância restante enquanto o pivô se aproxima.
		if (!CurrentPivotOffset.Equals(TargetPivotOffset, 1.f))
		{
			const FVector TargetPivot = Anchor + TargetPivotOffset;

			DrawDebugPoint(
				Context.World, TargetPivot, 8.f, FColor::Yellow,
				false, -1.f, SDPG_Foreground);

			DrawDebugLine(
				Context.World, Pivot, TargetPivot, FColor::Yellow,
				false, -1.f, SDPG_Foreground, 1.f);
		}

		// Ciano: limite de movimento no plano XY, centrado na âncora.
		if (bMove && MaxMoveRadius > 0.f)
		{
			DrawDebugCircle(
				Context.World, Anchor, MaxMoveRadius, 96, FColor::Cyan,
				false, -1.f, SDPG_Foreground, 1.f,
				FVector::ForwardVector, FVector::RightVector, false);
		}
	}
#endif
}

void UCameraBehavior_Default::ApplyZoom(const float DeltaTime, FMinimalViewInfo& InOutView)
{
	if (bZoom && bZoomFOV)
	{
		const float Zoom = ConsumeZoomInput();
		const float MaxFOVClamped = FMath::Max(MinFOV, MaxFOV);
		if (!bFOVInitialised)
		{
			// Start from the CameraData lens.
			TargetFOV = CurrentFOV = FMath::Clamp(InOutView.FOV, MinFOV, MaxFOVClamped);
			bFOVInitialised = true;
		}

		TargetFOV = FMath::Clamp(TargetFOV - Zoom * FOVZoomSpeed, MinFOV, MaxFOVClamped);

		CurrentFOV = (ZoomInterpSpeed > 0.f)
			? DynamicCameraMath::SmoothTo(CurrentFOV, TargetFOV, DeltaTime, ZoomInterpSpeed)
			: TargetFOV;

		InOutView.FOV = CurrentFOV;
	}
	else if (bZoom)
	{
		const float Zoom = ConsumeZoomInput();

		TargetDistance = FMath::Clamp(
			TargetDistance - Zoom * ZoomSpeed,
			MinDistance,
			FMath::Max(MinDistance, MaxDistance));

		CurrentDistance = (ZoomInterpSpeed > 0.f)
			? DynamicCameraMath::SmoothTo(CurrentDistance, TargetDistance, DeltaTime, ZoomInterpSpeed)
			: TargetDistance;
	}

	if (bOrthographic)
	{
		InOutView.ProjectionMode = ECameraProjectionMode::Orthographic;
		InOutView.OrthoWidth = FMath::Max(CurrentDistance, 1.f);
	}
	else
	{
		InOutView.ProjectionMode = ECameraProjectionMode::Perspective;
	}
}

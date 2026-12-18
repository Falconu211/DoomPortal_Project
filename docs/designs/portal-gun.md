# 設計書: portal-gun

- 状態: 実装済み
- 対象企画: [docs/plans/portal-gun.md](../plans/portal-gun.md)(P-01〜P-07 すべて)

## 前提・既存構造

### 確認済み(ファイルとエディタ MCP の読み取りで確認)

**APortal(`Source/DoomPortal_Project/Portal/Portal.h`)**
- `+X` が面の外向き。開口の幅は actor の `Y` 軸、高さは `Z` 軸。`PortalSize` は `FVector2D`(`X`=幅、`Y`=高さ。既定 120×200)で、public かつ `EditAnywhere`。
- `LinkTo(APortal*)`(相互リンク、旧リンクも外す)、`MovePortal(const FTransform&)`(位置と回転だけ変え、面を再検出する)、`SetPortalColor(FLinearColor)` が public。
- actor のスケールは `PortalSize` に畳み込まれて単位スケールに戻る。ガンは `PortalSize` だけを見ればよい。
- `Tick` は `TG_PostUpdateWork`。通過判定はトレースでなく、毎フレームの Overlap クエリ(`OverlapMultiByObjectType`)で行う。
- `PortalSurface` と `TravelTrigger` は `NoCollision`(`Portal.cpp:159`、`:171`)。視線トレースの `ECC_Visibility` はポータルに当たらない。
- ポータル用のカスタムチャンネルは無い(`ECC_GameTraceChannel1` は `Projectile` プロファイルが使っている)。`ECC_Visibility` などの標準チャンネルを使っている。

**ビルド・設定**
- `DoomPortal_Project.Build.cs` の依存は Core、CoreUObject、Engine、InputCore、PhysicsCore、Chaos。**EnhancedInput は無い**。
- `DefaultInput.ini` は EnhancedInput を既定入力クラスにしている。
- カスタムのトレースチャンネルは未定義。`DefaultEngine.ini` に `Projectile` プロファイルが `ECC_GameTraceChannel1` を参照しているだけ。
- Source に Automation Test は無い。`Portalable` の使用も無い。

**プレイヤーの銃の仕組み(`/Game/Player/`)**
- `BP_WeaponBase` は actor。`TryFire(Start, Direction, Shooter) -> bool`、`CanFire`(弾数・間隔・`WeaponSettings` を見る)、変数 `WeaponSettings`・`CurrentAmmo`・`bIsReloading`・`LastFireTime`、ディスパッチャー `OnAmmoChanged` を持つ。
- `BP_PlayerCharacter.Fire` は、カメラ位置とカメラの前方向を `GetCurrentWeapon()` の `TryFire` に渡すだけ。ポータルガンはこの経路で1つ目の入力を受けられる。
- `SpawnStartingWeapons`(`BeginPlay` で呼ぶ)は `BP_Weapon_Attack` と `BP_TestWeapon` を spawn して `RegisterWeapon` し、`CurrentWeaponIndex` を 0 にする。
- `SelectWeapon(Index)` は範囲内かつ現在と違うインデックスなら切り替える。`CycleWeapon` は `Weapons` の配列内で循環する。
- `IMC_Player`: `IA_Fire`=左クリック、`IA_Reload`=R、`IA_SelectWeapon1`=1、`IA_SelectWeapon2`=2、`IA_CycleWeapon`=ホイール、`IA_Grab`=E。**右クリックは未使用**。
- `BP_PlayerCharacter` の関数 `GetCurrentWeapon`(戻り値は武器 actor)がある。
- `Lvl_PortalTest` は `Content/Portal/Maps/`。`BP_Portal`(`Content/Portal/Blueprints/`)に `PortalMaterial` が設定されている想定。

### 未確認(実装中に確かめ、結果を「判断した点と理由」に書く)
- `BP_Portal` の `PortalMaterial` が実際に設定されているか。実行時に spawn した `APortal`(BeginPlay 以降)が、手置きと同じに動くか。
- `Lvl_PortalTest` の壁・床の Mobility(`Movable` か `Static` か)と、現在どの Pawn が操作しているか。
- 武器 UI が、`WeaponSettings` 無しの武器(弾数 0)を扱えるか。`NotifyCurrentAmmo` がどう使うか。
- UE 5.8 での `APlayerController::PushInputComponent` と、`UEnhancedInputComponent` を部品が自前で作る方法の API。
- `Weapons` 配列の型が `BP_WeaponBase` で、`BP_Weapon_PortalGun`(新規の子 BP)を入れられること。

## 実現方針

### 全体像

```
[IA_Fire 左クリック] → BP_PlayerCharacter.Fire → 現在の武器.TryFire(Start, Direction, Shooter)
                                                    │ (BP_Weapon_PortalGun が override)
                                                    ▼
[IA_PortalSecondary 右クリック]──────────→ UPortalGunComponent.FirePortal(Slot, Start, Direction)
  (部品が自前で束縛。選択中のみ有効)           │
                                              ├─ FPortalPlacement::Evaluate  … 設置できるか、できるなら FTransform
                                              └─ ポータルの spawn / MovePortal / LinkTo
```

### 部品: `UPortalGunComponent`(P-01、`UActorComponent`)
- 置き場所: `Source/DoomPortal_Project/Portal/PortalGun/`。
- 公開 API:
  - `FirePortal(EPortalGunSlot Slot, FVector Start, FVector Direction) -> bool`(`BlueprintCallable`。`BP_Weapon_PortalGun.TryFire` と入力ハンドラーの両方が使う)
  - `GetPortal(EPortalGunSlot) -> APortal*`
- 設定(`EditAnywhere`):
  - `PortalClass`(`TSubclassOf<APortal>`。既定値は `ConstructorHelpers::FClassFinder` で `/Game/Portal/Blueprints/BP_Portal.BP_Portal_C`。付けるだけで使えるようにするため。見つからない場合や、`PortalClass` が null の場合は、`APortal` へ代用せず、`FirePortal` が `Error` ログ(`LogDoomPortal`)を出して `false` を返す。素の `APortal` には `PortalMaterial` が無く、見た目が手置きと変わるため)
  - 設置判定に使う `PortalSize` は、`PortalClass` の CDO(`GetDefault<APortal>(PortalClass)->PortalSize`)から読む。spawn する実体の値と一致する。
  - `MaxRange`(既定 10000cm)
  - `SlotColors[2]`(1つ目は青、2つ目はオレンジ。2つを見分けるための既定色であり、演出ではない)
  - `bBindPrimaryInput`(既定 false。確認用アクターだけ true にする)
- 状態: `TObjectPtr<APortal> Portals[2]`(`EPortalGunSlot { Primary, Secondary }`)。ポータルが外部で破棄されたら null として扱う(`TObjectPtr` が null になるので、使う前に `IsValid` を見る)。
- 流れ(`FirePortal`):
  1. `Start`・`Direction` から `FPortalPlacement::Evaluate` を呼ぶ。
  2. 設置不可なら **何もせず `false` を返す**(P-05)。既存のポータルには触れない。
  3. 設置可で、その Slot のポータルが無ければ `SpawnActor`(`AlwaysSpawn`、評価した Transform で)。あれば `MovePortal`。
  4. 両方そろい、かつ未リンクなら `LinkTo`(P-03)。
  5. `true` を返す。ポータルの総数は 2 を超えない(スロットごとに最大 1)。
- 入力(右クリック=2つ目):
  - `BeginPlay` で、owner が `APawn` の場合に限り、`APawn::ReceiveControllerChangedDelegate` を購読し(`BeginPlay` 時点で `Controller` が既にあれば、その場でも1回処理する)、`Controller` が `APlayerController` なら `UEnhancedInputComponent` を部品が自前で作って `PushInputComponent` する(owner の `InputComponent` には触れない)。`IMC_PortalGun` を `AddMappingContext` する。コントローラーが外れたときは Pop と Remove を行う。
  - `IA_PortalSecondary` の `Started`(押した瞬間の1回だけ。長押しで毎フレーム `MovePortal` が走らないようにする)で、`PlayerCameraManager` のカメラ位置・前方向を使って `FirePortal(Secondary, …)` を呼ぶ。
  - **選択中のみ有効**: ハンドラーの先頭で「現在の武器が、この部品が持つ `BP_Weapon_PortalGun` か」を調べる。`GetCurrentWeapon`(下の「結合の名前」)で現在の武器 actor を取り、部品が `RegisterWeaponActor` で受け取っている actor と同じかを見る。
  - `bBindPrimaryInput` が true のときだけ、`IA_PortalPrimary`(左クリック。同じく `Started`)も束縛し、武器の選択判定を省く(確認用アクターは武器を持たない)。

### 設置判定: `FPortalPlacement`(P-02・P-04・P-05・P-06。状態を持たない静的関数群。`UWorld` を引数に取り、部品や武器には依存しない)
`Evaluate(World, Start, Direction, MaxRange, PortalSize, IgnoredActors, OtherPortal, CameraUp, OutTransform) -> EPortalPlacementResult` が、成功か、失敗の理由かを返す(理由は `NoHit`、`NotPortalable`、`Penetrating`、`DoesNotFit`、`OverlapsPortal`。ログと自動テストで使う)。

1. **視線**: `LineTraceSingleByChannel(ECC_Visibility)`。無視するのは、撃つ本人の actor と、ガンの2つのポータルと、ガンの武器 actor(`RegisterWeaponActor` で受け取ったもの。武器の見た目が射線を遮らないように、実装中に加えた)だけ。他は何も無視しない。最初に当たったものより先へは進まない(P-02)。当たらなければ `NoHit`。
   - ポータルの面は `NoCollision` なので、トレースは既存ポータルに当たらず、開口の裏の壁に届く。ポータルは「最初に当たったもの」に含めない(ポータルが視線を遮らない既存の作りに従う)。開口のすぐ裏の壁を狙うと、命中点は開口と同じ位置になり、手順4の「もう片方のポータルとの重なり」で `OverlapsPortal` になる。ポータル越しに見える向こう側の壁には、置かない(トレースはポータルの向こうへ曲がらない)。`bStartPenetrating` なら `Penetrating`。
2. **面の種別**(P-04): 当たった `UPrimitiveComponent` について、次をすべて満たすものだけを通す。満たさなければ `NotPortalable` で終える。先の `Portalable` は探さない。
   - コンポーネントタグ、または actor のタグのどちらかに `Portalable` がある。
   - `APawn` ではない。
   - `IsSimulatingPhysics()` ではない。
   - `Mobility == Static`(`Movable` や `Stationary` は動く物として設置しない)。`Lvl_PortalTest` の壁・床・天井が `Static` でなければ、Phase 2 で `Static` に直す。
   - (壁・床・天井の区別はしない。タグが前提で、上の条件が追加の除外)
3. **向き**: 設置の向きの `+X` は `ImpactNormal`。`+Z`(上)は、壁(`|N·Z| < 0.9`)ではワールドの上を面に射影したもの。床・天井(`|N·Z| >= 0.9`)ではカメラの前方向を面に射影したもの(射影の長さが 0.1 未満、つまり真下・真上を向いているときは、カメラの上方向を射影したもの。それも 0.1 未満なら、ワールドの `+X` を射影したもの)。`FRotationMatrix::MakeFromXZ` で回転を作る。位置は命中点から `+X` へ `PlacementOffset`(既定 0.5cm。ちらつき防止)。
4. **はみ出し・重なり**(P-06):
   - **格子サンプル**: 開口(幅 `PortalSize.X`×高さ `PortalSize.Y`)を、辺と角を含む格子で分ける(間隔 20cm 以下。既定の大きさで 7×11=77 点)。各点を、面の外側 `Probe`(5cm)から内側 `Probe` へ短くトレースし、すべてが次を満たすこと。
     - 当たる(当たらなければ、面の縁にかかっている=はみ出し)
     - 手順2の条件(`Portalable` など)を満たす
     - `ImpactNormal` が元の法線と `FitNormalToleranceDegrees`(既定 3°)以内
     - 命中点が元の面と同一平面(法線方向の距離が `FitPlaneTolerance`、既定 1cm 以内)
   - **前面の張り出し**: 開口の前(面から 2〜20cm)に薄い箱(縦横は開口より 1cm ずつ小さい)を置き、`ECC_WorldStatic` に重なるものがあれば `DoesNotFit`(格子の隙間に入る段差や柱を拾う)。
   - **もう片方のポータル**: 新しい開口と、もう片方のポータルの開口(位置・回転・`PortalSize`・厚み数 cm の薄い箱)を、**分離軸判定(OBB)**で比べ、重なれば `OverlapsPortal`。同一平面でも、垂直に接する面でも重なりを拾える。動かす側のポータル自身は比べない。
   - どれかに当たったら補正せず失敗にする(P-06、ユーザー決定)。

### BP_Weapon_PortalGun(P-07)
- `BP_WeaponBase` の子 BP(新規)。`/Game/Player/Weapons/` に置く。
- `TryFire` を override。`Shooter` の `PortalGunComponent` を `FindComponentByClass` で探し、`FirePortal(Primary, Start, Direction)` を呼んで、その結果を返す(`CanFire`、弾数、発射間隔は使わない)。部品が無ければ `false`。
- `BeginPlay` で `Owner`(プレイヤー)の部品に自分を渡す(`RegisterWeaponActor`)。`SpawnStartingWeapons` の既存の `SpawnActor` は、すでに Owner にプレイヤー自身を渡している(ノードの Owner ピンに `self` が接続されている)ので、クラスの差し替えだけで `Owner` が付く。
- `WeaponSettings` は、武器 UI が `None` で落ちる場合に限り、最小の設定アセットを割り当てる(未確認事項。実装時に確認する)。

### プレイヤー側の変更(P-07、ユーザー決定: `BP_TestWeapon` を置き換える)
変更は2つだけで、どちらも `BP_PlayerCharacter` の中の最小の変更。
1. `SpawnStartingWeapons` の2つ目の `SpawnActor` のクラスを `BP_TestWeapon` から `BP_Weapon_PortalGun` に変える(ノードのクラスを差し替えるだけ。`RegisterWeapon` 以降はそのまま)。これでポータルガンが 2 キーとホイールのスロットに入る。
2. `UPortalGunComponent` をコンポーネントとして追加する。

**企画の制約との関係**: 企画は「部品はプレイヤー Blueprint に直接書き込まない」「P-07 のためのプレイヤー側の変更は最小」と定める。部品(P-01)の処理はすべて `UPortalGunComponent` に置き、プレイヤー BP に書くロジックは無い。上の2つは、P-07(既存の切り替えスロットに入れる)のために必要な最小の変更で、スロットの置き換えはユーザーが決めた(この設計の作成時の質問への回答)。

**この変更は `.uasset` で、他の担当者の変更と競合する。** 統合時は、チームの `BP_PlayerCharacter` に同じ2つの操作(クラスの差し替えと部品の追加)を手で行えば済むよう、手順を PR の説明に書く。`BP_PlayerCharacter` 自体は、このブランチでは変更するが、ほかの内容は触らない。

### 結合の名前(魔法の文字列)について
`BP_PlayerCharacter` は BP のため、C++ からは関数名で呼ぶしかない場所が1つだけある。`GetCurrentWeapon`(`UFunction`)を、部品が `FindFunction` + `ProcessEvent` で呼ぶ。
- 名前は定数1か所(`PortalGunBlueprintBindings`)に集める。
- `BeginPlay` で `FindFunction` を確かめ、無ければ **ログで `Error` を出して右クリック入力を無効にする**(黙って動かない状態にしない)。
- 自動テストで、`BP_PlayerCharacter` にこの関数が存在することを確かめる(関数名が変わったら CI でなくテストで気づける)。

### 入力アセット
- `IA_PortalSecondary`、`IA_PortalPrimary`、`IMC_PortalGun` を `Content/Portal/Input/` に新規作成する(`Content/Player/` は他の担当者の領域なので避ける)。
- `IMC_PortalGun`: 右クリック → `IA_PortalSecondary`、左クリック → `IA_PortalPrimary`(後者は `bBindPrimaryInput` の確認用アクターだけが使う)。`IMC_Player` には触れない。
- `IMC_PortalGun` は低い優先度(0)で追加する。`IMC_Player` の優先度は 1。

### エラー・境界条件
- `Direction` がゼロ長: `NoHit` 扱いで何もしない。
- `World` が無い、`PortalClass` が無い: `false` を返してログ(`LogDoomPortal`)に出す。
- ポータルが外部から破棄された: そのスロットは「無い」扱いで、次の入力で新たに spawn する。
- 片方だけ存在する間は、リンクされない1つのポータルとして存在する(`APortal` の既存の挙動)。
- 部品が `EndPlay` するとき: ポータルは破棄しない(レベルの寿命に任せる)。入力は `RemoveMappingContext` と `PopInputComponent` で戻す。

## 実装フェーズ

### Phase 1: 設置判定(FPortalPlacement)と自動テスト
- 対象 P-ID: P-02、P-04、P-05、P-06
- 変更範囲:
  - `Source/DoomPortal_Project/Portal/PortalGun/PortalPlacement.h/.cpp`(新規)
  - `Source/DoomPortal_Project/Tests/PortalPlacementTests.cpp`(新規。`WITH_DEV_AUTOMATION_TESTS` で囲む)
  - `DoomPortal_Project.Build.cs`(依存は後の Phase で追加するので、この Phase では変更しない)
- 完了条件:
  - `Evaluate` が、設計の手順1〜4のとおりに成功・失敗の理由を返す。
  - 自動テスト(下)がすべて通り、モジュールがビルドできる。
- 確認方法: `UnrealEditor-Cmd` で `Automation RunTests DoomPortal.PortalGun` を実行する。テストは一時ワールド(`UWorld::CreateWorld(EWorldType::Game, …)` を `InitializeNewWorld` で物理シーンつきにして初期化し、`InitializeActorsForPlay` / `BeginPlay` まで進める。この手順でトレースが当たるかは未確認で、Phase 1 の最初に確かめる。だめなら、エディタのテスト用ワールド(`FAutomationEditorCommonUtils::CreateNewMap`)に切り替え、その旨を「判断した点と理由」に書く)に、タグ付きの `AStaticMeshActor`(`/Engine/BasicShapes/Cube`)を並べて検証する。
  - 検証する場合: タグ付きの壁(成功。向きと位置)、タグ無しの壁(`NotPortalable`)、手前にタグ無しの物があり奥にタグ付きの壁(`NotPortalable`)、`Pawn` / 物理シミュレーション中のメッシュ / `Movable` のメッシュ(`NotPortalable`)、カメラが真下を向いたときの向きの代替(床で成功)、床と天井(成功)、壁の縁(`DoesNotFit`)、壁の角を跨ぐ(`DoesNotFit`)、段差(`DoesNotFit`)、もう片方のポータルとの重なり(`OverlapsPortal`)、OBB の判定そのもの(離れている・接する・重なる・垂直に接する)。
- 状態: 完了
- 判断した点と理由:
  - 一時ワールド(`UWorld::CreateWorld(EWorldType::Game, false)` + `GEngine->CreateNewWorldContext` + `InitializeActorsForPlay`、エンジンの `FActorTestSpawner` と同じ手順)でトレースが当たることを確かめた。設計書が心配していた物理シーンの初期化は不要で、エディタのテスト用ワールドへの切り替えもしていない。`Tick` も要らなかった。
  - `Evaluate` に `CameraUp` 引数を足した。設計の「真下・真上のときはカメラの上方向」を、`Direction` だけでは決められないため。
  - `OtherPortal` は `Evaluate` の中で無視リストに加える。使用中のポータルの枠は `ECC_WorldStatic` を Block するので、呼び出し側が忘れると `OverlapsPortal` でなく `DoesNotFit` になるため。
  - 前面の張り出しの判定は `OverlapAnyTestByObjectType(ECC_WorldStatic)` にした。チャンネルで調べると、`WorldStatic` を Block する Pawn の capsule まで拾うため。
  - 接するだけの OBB は「重ならない」とする(隙間 0.01cm 以内)。ポータルを隣に並べられるようにするため。
  - `OtherPortal` は前面の張り出しの判定でも無視する。使用中のポータルの枠は面の裏側に伸びるので、同じ面や垂直な面の前の空間には入らず、ポータル同士の重なりは OBB の判定が受け持つ。
  - `World` が無いときは `NoHit` を返す。エラーログを出す責任は呼び出し側(Phase 2 の部品)に置く。
  - `IsSimulatingPhysics` の条件は、`Movable` の条件と別には試せない(物理シミュレーションは `Movable` が前提)。設計どおりに残し、テストは両方を含む形になっている。
  - テストを書いたあとの `audit` の指摘で、実行しても失敗しないテスト(回転の行列式)を直し、プローブ(平面の距離と法線の傾き)だけが落とすケースを足した。
- 補足: `Portal/PortalGun/` は `PublicIncludePaths` に無い(`DoomPortal_Project.Build.cs:18-21`)。include は既存の `Portal/` と同じ書き方(モジュールのルートからの相対パス)に合わせる。

### Phase 2: 部品(UPortalGunComponent)と確認用アクター、テストレベルのタグ
- 対象 P-ID: P-01、P-03、P-05
- 変更範囲:
  - `PortalGunComponent.h/.cpp`、`PortalGunBlueprintBindings.h`(新規)
  - `DoomPortal_Project.Build.cs`(`EnhancedInput` を追加)
  - `Content/Portal/Input/`(`IA_PortalPrimary`、`IA_PortalSecondary`、`IMC_PortalGun`)
  - `Content/Portal/Blueprints/BP_PortalGunTestPawn`(`Character` を親にし、カメラと `UPortalGunComponent`(`bBindPrimaryInput` = true)を持つ。プレイヤー BP とは無関係)
  - `Lvl_PortalTest`: 壁・床・天井の一部に `Portalable` を付ける。タグの無い壁、タグ無しの物を手前に置いた壁、小さな `Portalable` の面(はみ出し確認用)を追加する。`BP_PortalGunTestPawn` を配置して `AutoPossessPlayer` にする。
- 完了条件:
  - 確認用アクターで、左クリックと右クリックで 1つ目・2つ目が出て、行き来できる。同じ入力でもう一度出すと移り、総数は 2 のまま。
  - `Portalable` の無い面、手前に別の物がある壁、はみ出す位置、もう片方と重なる位置では何も起きない。既存のポータルは動かない。
  - 床と天井にも出せる。
- 確認方法: Automation で部品の動作テスト(`FirePortal` を直接呼び、スロットごとの数・移動・リンクを確認)、Unreal エディタの PIE。PIE の確認は人が行う部分を、完了報告の「確認していないこと」に書く。
- 状態: 完了
- 判断した点と理由:
  - `BP_PortalGunTestPawn` の親は `Character` でなく `BP_FirstPersonCharacter` にした。`Lvl_PortalTest` の game mode が `BP_FirstPersonGameMode` で、移動と視点の入力がすでにあるため。部品(`bBindPrimaryInput`=true)と入力アセットの参照は、この BP のコンポーネントに明示で設定した。
  - `SlotColors[2]` は静的配列で Blueprint に出せないため、`BlueprintReadOnly` を外して `EditAnywhere` だけにした。
  - `FirePortal` は内部で `PlacePortal(Slot, Start, Direction, CameraUp)` を呼ぶ。入力経由(`FireFromCamera`)はカメラの上方向を渡し、公開の `FirePortal` はオーナーのカメラから上方向を取る。カメラが無いときの上方向はゼロ(設計の「ワールドの +X」へ落ちる)。
  - 無視リストにガンの武器 actor を加えた(武器の見た目が射線を遮らないように)。
  - `Lvl_PortalTest` は、`Floor_0` を `Movable` から `Static` に直し、床・天井(`StaticMeshActor_59`)・外壁の8つに `Portalable` を付けた。確認用に `PGTest_WallTagged`(タグ有りの壁)、`PGTest_WallUntagged`(タグ無し)、`PGTest_BlockerUntagged`(手前の柱)、`PGTest_SmallFace`(幅80cm の面)を `PortalGunTest` フォルダに置いた。外壁は厚さが段になっていて高さ 200cm 以下なので、大きな開口(200cm)は壁の上端ぎりぎりになる。大きなパネルは `PGTest_WallTagged`(高さ 400cm)で試す。
  - 入力アセットの既定値は `ConstructorHelpers` で付ける。アセットを作ったあとにエディタを再起動すれば読み込まれる(worktree のテストでは読み込まれることを確認した)。
  - 一時ワールドでの部品テストは `World->BeginPlay()` を呼んでから行う。`APortal` の `BeginPlay` が動いていても、スポーン・移動・リンクが通ることを確かめた。
  - 右クリックの `IMC_PortalGun`(優先度0)は、武器の選択と関係なく有効になる。`IMC_Player`(優先度1)に右クリックの割り当てが無いことは確認済み。他の武器が右クリックを使うようになったら見直す。

### Phase 3: ポータルガンを切り替えスロットに入れる
- 対象 P-ID: P-07、P-01
- 変更範囲:
  - `Content/Player/Weapons/BP_Weapon_PortalGun`(新規。`BP_WeaponBase` の子)
  - `Content/Player/Blueprints/BP_PlayerCharacter`(`SpawnStartingWeapons` のクラス差し替えと、`UPortalGunComponent` の追加。上の2点だけ)
  - `PortalGunComponent`(`RegisterWeaponActor` と、右クリックの選択判定)
  - 自動テスト(`BP_PlayerCharacter` に `GetCurrentWeapon` が存在すること)
- 完了条件:
  - `Lvl_PlayerTest`(または `Lvl_PortalTest` にプレイヤーを置いたもの)で、2 キーまたはホイールでポータルガンを選ぶと、左・右クリックでポータルが出る。
  - 1 キーの武器(`BP_Weapon_Attack`)を選んでいる間は、右クリックでポータルが出ず、左クリックは従来どおり撃つ。
  - 武器 UI(弾数表示など)でエラーが出ない。
- 確認方法: Automation(関数の存在)、PIE(キー・ホイール・クリック。人が行う部分を完了報告に書く)、出力ログに `Error` が無いこと。
- 状態: 完了
- 判断した点と理由:
  - `BP_Weapon_PortalGun` は設計書の置き場所のとおり `/Game/Player/Weapons/` に置いた(Phase 3 の「変更範囲」の `Content/Player/Weapons/` と同じ)。`TryFire` は `GetComponentByClass` で `Shooter` の `PortalGunComponent` を探して `FirePortal(Primary)` を呼び、見つからなければ `false`。`BeginPlay` は `Owner` の部品に `RegisterWeaponActor(self)` を呼び、部品が無ければ画面とログに文字を出す。
  - `BP_PlayerCharacter` の変更は2点だけ。`SpawnStartingWeapons` の2つ目の `SpawnActor` のクラスを `BP_TestWeapon` から `BP_Weapon_PortalGun` にした(クラスのピンの値の差し替えのみ。Owner のピンは `self` のまま)。`PortalGun` コンポーネントを追加した(既定値で `BP_Portal` と入力アセットを参照する)。
  - `BP_TestWeapon` の参照元は `BP_PlayerCharacter` だけだった(エディタの参照元検索ツール `get_referencers` の結果。コードでは再確認していない)。差し替えで外れるので、他の場所への影響は無い見込み。`BP_TestWeapon` 自体は消していない。
  - 武器 UI: `GetMaxAmmo` は `WeaponSettings` が無いとき 0 を返す(Blueprint のグラフを読んだ結果。実行では未確認)ので、設定アセットは足していない。
  - 自動テスト: `BP_PlayerCharacter` に `GetCurrentWeapon`(Actor を返す)があること(`PlayerBinding`)と、`BP_Weapon_PortalGun` の `BeginPlay` が部品に武器を登録すること、`TryFire` が部品を通してポータルを出し、部品の無い撃ち手では `false` で既存のポータルを動かさないこと(`Weapon`)を確かめる。登録の確認のため `GetRegisteredWeapon()` を足した。
  - **PIE は未確認。** 2 キー・ホイールでの切り替え、左・右クリック、1 キーの武器で右クリックが効かないこと、武器 UI、出力ログの `Error` の有無は、実行して確かめていない。完了条件の3つは人の確認待ちで、状態「完了」は実装とテストが済んだ意味であり、PIE の確認が済んだ意味ではない。
  - `BP_PlayerCharacter` に `PortalGun` コンポーネントが付いていることは、自動テストでは確かめていない(エディタ上で追加し、再起動後に既定値が読めることだけを見た)。
  - `BP_PlayerCharacter.uasset` はメインの作業フォルダでエディタを開いて編集し、保存したファイルをこのブランチにコピーした(エディタが開いているのはメインのフォルダのため)。

## 未確定事項・リスク

以下で「止まる場所5」と書いたものは、実装を止めて、ユーザーに状況と選択肢を尋ねることを指す(`/dev-impl` の共通ルール)。

- **`BP_PlayerCharacter` が `.uasset` で、他の担当者の変更と競合する。** 差分で衝突を解決できない。統合の担当者は、2つの操作を手で再現する。手順は PR の説明に書く。
- **`BP_TestWeapon` を外す。** 他の場所(テストレベルなど)がこの武器に依存していないかを、Phase 3 で `grep` する。依存があれば、止まる場所5で尋ねる。
- **視線トレースの `ECC_Visibility` が、壁を Block しない場合**がある(未確認)。その場合は専用のトレースチャンネルを `DefaultEngine.ini` に定義する(設計の変更として、設計書に記録する)。
- **武器 UI が、弾数 0 / 設定無しの武器で落ちる場合**、最小の設定アセットを足す(Phase 3)。
- **`Lvl_PortalTest` の未コミットの変更**(`__ExternalActors__` の2つの `.uasset`)がすでにある。Phase 2 の `Lvl_PortalTest` の編集と混ざる。実装の前に、ユーザーに退避または commit を頼む(止まる場所5)。
- **エンジン API**(`PushInputComponent`、部品が自前で作る `UEnhancedInputComponent`)は UE 5.8 での使い方を、実装時に公式ドキュメントで確かめる。
- **`WITH_DEV_AUTOMATION_TESTS`** は、Shipping ビルドでテストコードが入らないようにするための標準のマクロで、ゲームの挙動を分岐させない。テスト以外のコードにはこのマクロを使わない。
- 床・天井で、ポータルの「上」の向きが見て自然かは、実際に見て確かめる(動作の正しさには影響しない)。

## やらないこと

- `APortal` の挙動の変更(リンク、ワープ、描画。企画の対象外)。
- 銃の見た目、発射音、発射演出、ポータル開閉の演出、照準の表示(UI)。
- 位置の補正(はみ出す位置を、ずらして置くこと)。
- 3 キーの追加。`IMC_Player` と既存の `IA_*` の変更。
- 複数人プレイ。
- 設置できる面の指定を、タグ以外の方法(専用コリジョンチャンネル、物理マテリアルなど)で行うこと(視線トレースの Block が足りない場合を除く)。

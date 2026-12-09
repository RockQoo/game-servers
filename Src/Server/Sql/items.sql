-- =============================================================================
-- items -- 가방(아이템 묶음)
--
-- 적용 순서: players.sql **다음**(player_id 를 FK 로 참조한다).
-- =============================================================================

-- 행 하나 = 묶음(스택) 하나. item_id 는 **묶음이 처음 생길 때** Zone 이 발급한 RUID 라 전역 유일이고,
-- 같은 종류를 더 주우면 새 행이 아니라 그 행의 item_count 만 바뀐다. 그래서 mail_id 처럼 단독 PK + 클러스터다.
--
-- delete_ut: 규칙 5(소프트 삭제, mails.sql 과 같은 모양). 0 이면 살아 있는 묶음이다. 다 팔거나 다 먹은 묶음(Zone 의 ItemDelTask)은
-- 행을 지우지 않고 usp_items_delete 가 삭제 시각만 남긴다(2026-12-10, 상점·물약 도입, Docs/npc-shop.html).
IF OBJECT_ID('dbo.items', 'U') IS NULL
CREATE TABLE dbo.items
(
    item_id    BIGINT   NOT NULL,
    player_id  BIGINT   NOT NULL,
    item_type  SMALLINT NOT NULL,
    item_count INT      NOT NULL,
    delete_ut  BIGINT   NOT NULL CONSTRAINT df_items_delete_ut DEFAULT 0,
    CONSTRAINT pk_items PRIMARY KEY CLUSTERED (item_id),
    CONSTRAINT ck_items_type CHECK (item_type > 0),
    CONSTRAINT ck_items_count CHECK (item_count > 0),
    CONSTRAINT fk_items_players FOREIGN KEY (player_id) REFERENCES dbo.players (player_id)
);
GO

-- 마이그레이션: delete_ut(2026-12-10). 기존 행은 모두 살아 있는 묶음(0)이다. 아래 SP·인덱스가 열을 쓰므로 다른 배치(GO)로 먼저 둔다.
IF COL_LENGTH('dbo.items', 'delete_ut') IS NULL
    ALTER TABLE dbo.items
      ADD delete_ut BIGINT NOT NULL CONSTRAINT df_items_delete_ut DEFAULT 0;
GO

-- 마이그레이션: 예전 ix_items_player(player_id 만)는 지운 묶음마다 키 조회를 한 뒤 버린다. delete_ut 가 키에 없으면 지우고 아래에서 다시 만든다.
IF EXISTS (SELECT 1 FROM sys.indexes
            WHERE name = 'ix_items_player' AND object_id = OBJECT_ID('dbo.items'))
   AND NOT EXISTS (SELECT 1
                     FROM sys.indexes i
                     JOIN sys.index_columns ic ON ic.object_id = i.object_id AND ic.index_id = i.index_id
                     JOIN sys.columns c ON c.object_id = ic.object_id AND c.column_id = ic.column_id
                    WHERE i.name = 'ix_items_player' AND i.object_id = OBJECT_ID('dbo.items')
                      AND c.name = 'delete_ut' AND ic.key_ordinal > 0)
DROP INDEX ix_items_player ON dbo.items;
GO

-- "그 사람의 가방 전부"가 로그인마다 도는 조회다(usp_players_load ③, delete_ut = 0).
-- delete_ut 를 키에 함께 넣어 지운 묶음을 인덱스 단계에서 거른다(mails.sql 의 ix_mails_player 와 같다).
IF OBJECT_ID('dbo.items', 'U') IS NOT NULL
   AND NOT EXISTS (SELECT 1 FROM sys.indexes
                    WHERE name = 'ix_items_player' AND object_id = OBJECT_ID('dbo.items'))
CREATE NONCLUSTERED INDEX ix_items_player ON dbo.items (player_id, delete_ut);
GO

-- -----------------------------------------------------------------------------
-- 묶음 저장. 새 묶음(Zone 의 ItemAddTask)과 개수 변경(ItemCountTask)이 같은 SP 를 쓴다 -- 둘 다 "이 itemId 의
-- 개수는 이제 이것"이고, 개수는 증감이 아니라 **절대값**이다(Zone 이 이미 확정한 값, usp_currencies_upsert 와 같은 이유).
-- -----------------------------------------------------------------------------
CREATE OR ALTER PROCEDURE [dbo].[usp_items_upsert]
    @is_trans_outside TINYINT,
    @item_id          BIGINT,
    @player_id        BIGINT,
    @item_type        SMALLINT,
    @item_count       INT
AS
BEGIN
    SET NOCOUNT ON;
    SET XACT_ABORT ON;
    DECLARE @ret_val INT = 0;

    IF @is_trans_outside = 0 AND XACT_STATE() = -1
    BEGIN SET @ret_val = 0xA0000001; GOTO ErrorHandler; END;

    BEGIN TRY
        IF @is_trans_outside = 0 BEGIN TRANSACTION;

        MERGE dbo.items AS target
        USING (SELECT @item_id AS item_id) AS source
           ON target.item_id = source.item_id
        WHEN MATCHED THEN
            UPDATE SET item_count = @item_count
        WHEN NOT MATCHED THEN
            INSERT (item_id, player_id, item_type, item_count)
            VALUES (@item_id, @player_id, @item_type, @item_count);

        IF @@ROWCOUNT <> 1
        BEGIN SET @ret_val = 0xA0040001; GOTO ErrorHandler; END;

        IF @is_trans_outside = 0 COMMIT TRANSACTION;
    END TRY
    BEGIN CATCH
        SET @ret_val = 0xA0000000 + ERROR_NUMBER();
        GOTO ErrorHandler;
    END CATCH

ErrorHandler:
    IF @is_trans_outside = 0 AND XACT_STATE() <> 0
        ROLLBACK TRANSACTION;

    RETURN @ret_val;
END
GO

-- -----------------------------------------------------------------------------
-- 규칙 5: 묶음 삭제(Zone 의 ItemDelTask). 행을 지우지 않고 삭제 시각만 남긴다. 이름이 delete 인 이유는 usp_mails_delete 와 같다.
-- 영향 행 0 은 어긋남이다(World 캐시 Verify 가 살아 있는 묶음만 통과시킨다) -- 우편과 달리 겹치는 만료 경로가 없다.
-- -----------------------------------------------------------------------------
CREATE OR ALTER PROCEDURE [dbo].[usp_items_delete]
    @is_trans_outside TINYINT,
    @item_id          BIGINT,
    @player_id        BIGINT,
    @delete_ut        BIGINT
AS
BEGIN
    SET NOCOUNT ON;
    SET XACT_ABORT ON;
    DECLARE @ret_val INT = 0;

    IF @is_trans_outside = 0 AND XACT_STATE() = -1
    BEGIN SET @ret_val = 0xA0000001; GOTO ErrorHandler; END;

    BEGIN TRY
        IF @is_trans_outside = 0 BEGIN TRANSACTION;

        UPDATE dbo.items
           SET delete_ut = @delete_ut
         WHERE item_id = @item_id
           AND player_id = @player_id
           AND delete_ut = 0;

        IF @@ROWCOUNT <> 1
        BEGIN SET @ret_val = 0xA0040002; GOTO ErrorHandler; END;

        IF @is_trans_outside = 0 COMMIT TRANSACTION;
    END TRY
    BEGIN CATCH
        SET @ret_val = 0xA0000000 + ERROR_NUMBER();
        GOTO ErrorHandler;
    END CATCH

ErrorHandler:
    IF @is_trans_outside = 0 AND XACT_STATE() <> 0
        ROLLBACK TRANSACTION;

    RETURN @ret_val;
END
GO

-- =============================================================================
-- items -- 가방(아이템 묶음)
--
-- 적용 순서: players.sql **다음**(player_id 를 FK 로 참조한다).
-- =============================================================================

-- 행 하나 = 묶음(스택) 하나. item_id 는 **묶음이 처음 생길 때** Zone 이 발급한 RUID 라 전역 유일이고,
-- 같은 종류를 더 주우면 새 행이 아니라 그 행의 item_count 만 바뀐다. 그래서 mail_id 처럼 단독 PK + 클러스터다.
--
-- delete_ut 가 없다. 아이템을 버리거나 쓰는 기능이 아직 없어 묶음이 사라지는 경로가 없다 -- 생기면
-- 규칙 5(소프트 삭제)대로 여기에 컬럼과 usp_items_delete 가 같이 들어온다.
IF OBJECT_ID('dbo.items', 'U') IS NULL
CREATE TABLE dbo.items
(
    item_id    BIGINT   NOT NULL,
    player_id  BIGINT   NOT NULL,
    item_type  SMALLINT NOT NULL,
    item_count INT      NOT NULL,
    CONSTRAINT pk_items PRIMARY KEY CLUSTERED (item_id),
    CONSTRAINT ck_items_type CHECK (item_type > 0),
    CONSTRAINT ck_items_count CHECK (item_count > 0),
    CONSTRAINT fk_items_players FOREIGN KEY (player_id) REFERENCES dbo.players (player_id)
);
GO

-- "그 사람의 가방 전부"가 로그인마다 도는 조회다.
IF OBJECT_ID('dbo.items', 'U') IS NOT NULL
   AND NOT EXISTS (SELECT 1 FROM sys.indexes
                    WHERE name = 'ix_items_player' AND object_id = OBJECT_ID('dbo.items'))
CREATE NONCLUSTERED INDEX ix_items_player ON dbo.items (player_id);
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

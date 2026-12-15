# Tiến độ: Ngô Quang Anh – 7/10 điểm

| Nhiệm vụ | Điểm | Trạng thái |
|---|---|---|
| Liệt kê danh sách nhóm (LSGRP) | 1 | Xong |
| Liệt kê thành viên trong nhóm (MEMBERS) | 1 | Xong |
| Yêu cầu tham gia nhóm và phê duyệt (JOIN, REQUESTS, APPROVE, REJECT) | 2 | Xong |
| Rời nhóm (LEAVE) | 1 | Xong |
| Xóa thành viên khỏi nhóm (KICK) | 1 | Xong |
| Mời tham gia nhóm và xem lời mời (INVITE, INVITATIONS) | 1 trong 2 | Xong |
| Chấp nhận, từ chối lời mời (ACCEPTINV, REJECTINV) | 1 trong 2 | **Chưa** |
| Liệt kê nội dung thư mục (LIST) | 2 | **Chưa** |

## Còn phải làm

- **Phê duyệt lời mời:** thêm ACCEPTINV và REJECTINV. Hiện người được mời chỉ xem được lời mời,
  chưa vào nhóm bằng lời mời được.
- **LIST:** cần phần kiểm tra đường dẫn của nhánh `nam`.

## Phụ thuộc phần của người khác

- Quyền người gọi (515/535) đã được kiểm tra bằng `require_group` của Hải Anh.
- LEAVE của trưởng nhóm cuối cùng chỉ xóa được nhóm khi thư mục nhóm rỗng, còn file thì trả 480.
  Phải chờ phần xóa thư mục của Nam.
- TRANSFERLEAD không nằm trong nhiệm vụ của ai nên chưa làm.

## Code ở đâu

`TCP_Server/group.c`, từ `cmd_lsgrp` trở xuống.

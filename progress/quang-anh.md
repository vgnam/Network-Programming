# Tiến độ: Ngô Quang Anh – 6/10 điểm

| Nhiệm vụ | Điểm | Trạng thái |
|---|---|---|
| Liệt kê danh sách nhóm (LSGRP) | 1 | Xong |
| Liệt kê thành viên trong nhóm (MEMBERS) | 1 | Xong |
| Yêu cầu tham gia nhóm và phê duyệt (JOIN, REQUESTS, APPROVE, REJECT) | 2 | Xong |
| Rời nhóm (LEAVE) | 1 | Xong |
| Xóa thành viên khỏi nhóm (KICK) | 1 | Xong |
| Mời tham gia nhóm và phê duyệt (INVITE, INVITATIONS, ACCEPTINV, REJECTINV) | 2 | **Chưa** |
| Liệt kê nội dung thư mục (LIST) | 2 | **Chưa** |

## Còn phải làm

- **Lời mời:** thêm danh sách lời mời và 4 lệnh. Một người chỉ có tối đa một yêu cầu
  hoặc lời mời cho một nhóm.
- **LIST:** cần phần kiểm tra đường dẫn của nhánh `nam`.

## Phụ thuộc phần của người khác

- **Chưa kiểm tra quyền người gọi** (515/535): ai đăng nhập rồi cũng APPROVE, REJECT, KICK,
  xem REQUESTS và MEMBERS được. Phải chờ phần kiểm soát quyền của Hải Anh.
- LEAVE của trưởng nhóm cuối cùng chỉ xóa được nhóm khi thư mục nhóm rỗng, còn file thì trả 480.
  Phải chờ phần xóa thư mục của Nam.
- TRANSFERLEAD không nằm trong nhiệm vụ của ai nên chưa làm.

## Code ở đâu

`TCP_Server/group.c`, từ `cmd_lsgrp` trở xuống.
